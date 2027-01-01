/*
 * Copyright (c) Atmosphère-NX
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms and conditions of the GNU General Public License,
 * version 2, as published by the Free Software Foundation.
 *
 * This program is distributed in the hope it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 * FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License for
 * more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */
#pragma once

#include <haze/common.hpp>
#include <haze/ptp_responder_types.hpp>
#include <haze/borrowed_ring.hpp>
#include <haze/settings.hpp>
#include <malloc.h>
#include <plugin_cores.h>

namespace haze {

    /* Receives a host-to-device file transfer with the SD writes on a second thread, so that
     * USB keeps receiving while the card writes. A ring of FsBufferSize slots sits between the
     * two: the USB side fills a slot and hands it over, the writer thread writes it and gives
     * it back. When the card stalls (cluster allocation, the card's own housekeeping) USB goes
     * on filling free slots instead of stopping at once, so a deeper ring hides longer stalls.
     *
     * The ring is borrowed for the transfer from the kernel heap (up to upload_buffer_mb, and
     * never so much that less than memory::ReserveSize of system memory stays free), and given
     * back when the transfer ends, so the module still sits at its 2 MiB heap when idle.
     * Switch 2: by growing the process heap past what newlib uses. Switch 1: newlib's heap is
     * a static array (main.cpp), so the kernel heap is free and the ring is all of it. Slots that are next to each other in the ring
     * and in the file go to the card as one write (up to MaxWriteSize, and the writer waits for
     * that much while the transfer goes on).
     * Otherwise, and if the heap cannot grow: the static file_system_data_buffer plus up to two
     * heap slots. With no second slot or no thread, every Submit writes at once, as before. */
    class OverlappedFileWriter {
        private:
            static constexpr size_t RingMaxSize   = static_cast<size_t>(settings::MaxUploadBufferMb) * 1_MB;
            static constexpr size_t RingMinSize   = memory::BorrowedRing::MinSize;
            /* The card writes faster in large pieces (log 2026-12-17: ~37 MB/s at 0.5 MiB a write,
             * ~45 MB/s at 1.1 MiB), so the writer waits for this much before writing, unless the
             * transfer is ending or the next slot doesn't follow on. */
            static constexpr size_t MaxWriteSize  = 4_MB;
            static constexpr int MaxHeapSlots     = 2;
            static constexpr int MaxSlots         = RingMaxSize / FsBufferSize;
            static constexpr size_t ThreadStackSize = 16_KB;
            /* A file of unknown size (4 GiB or more: the host gives no length) is grown this far
             * ahead of the data, so the card allocates in large steps instead of on every write.
             * SendObject cuts it back to what arrived. */
            static constexpr s64 GrowStep = 64_MB;

            static_assert(MaxSlots >= 1 + MaxHeapSlots);

            struct Slot {
                u8 *buffer;
                s64 offset;
                u32 size;
            };
        private:
            FsFile *m_file;
            /* Kept off the caller's stack (one writer at a time). */
            static inline Slot s_slot_storage[MaxSlots];
            Slot *m_slots;
            int m_num_slots;
            int m_max_merge;
            bool m_heap_slots;      /* slots 1.. came from malloc */
            memory::BorrowedRing m_ring;

            /* Guarded by m_mutex. */
            Mutex m_mutex;
            CondVar m_cond;
            int m_fill_index;   /* next slot the USB side fills */
            int m_write_index;  /* next slot the writer writes */
            int m_pending;      /* slots handed over and not yet written */
            bool m_stop;
            bool m_draining;    /* Finish: write what is left without waiting for a full batch */
            Result m_result;

            Thread m_thread;
            bool m_threaded;

            /* Grow-ahead (unknown size only): the file's size as last set. */
            bool m_grow;
            s64 m_allocated;

            /* For the transfer log: time on the card, and time USB waited for a free slot. */
            u64 m_start_tick;
            u64 m_bytes;
            u64 m_write_ticks;
            u64 m_max_write_ticks;
            u32 m_writes;
            u64 m_grow_ticks;
            u32 m_grows;
            u64 m_wait_ticks;
            u32 m_waits;
        private:
            /* One write to the card, growing the file first when it is of unknown size. Called by
             * the writer thread, or by Submit when serial: never by both. */
            Result WriteAt(s64 offset, const u8 *buffer, u64 size) {
                const s64 end = offset + static_cast<s64>(size);
                if (m_grow && end > m_allocated) {
                    const u64 grow_start = armGetSystemTick();
                    s64 target = (end + GrowStep - 1) / GrowStep * GrowStep;
                    if (target < end + GrowStep / 2) {
                        target += GrowStep;
                    }
                    /* Near a full card the step may not fit when the data still does. */
                    if (R_FAILED(fsFileSetSize(m_file, target))) {
                        target = end;
                        const Result rc = fsFileSetSize(m_file, target);
                        if (R_FAILED(rc)) {
                            HAZE_LOG("  growing the file to %lld bytes failed: %s", static_cast<long long>(target), mtplog::ResultText(rc.GetValue()).text);
                            R_THROW(rc);
                        }
                    }
                    m_allocated = target;
                    m_grow_ticks += armGetSystemTick() - grow_start;
                    m_grows++;
                }

                const u64 start = armGetSystemTick();
                const Result rc = fsFileWrite(m_file, offset, buffer, size, FsWriteOption_None);
                const u64 ticks = armGetSystemTick() - start;
                m_write_ticks += ticks;
                m_max_write_ticks = std::max(m_max_write_ticks, ticks);
                m_writes++;
                if (R_SUCCEEDED(rc)) {
                    m_bytes += size;
                } else {
                    HAZE_LOG("  file write of %llu bytes at offset %lld failed: %s", static_cast<unsigned long long>(size),
                             static_cast<long long>(offset), mtplog::ResultText(rc.GetValue()).text);
                }
                R_RETURN(rc);
            }

            void LogStats() const {
                if (!mtplog::IsOpen() || m_writes == 0) {
                    return;
                }
                const u64 total_ms = armTicksToNs(armGetSystemTick() - m_start_tick) / 1'000'000ull;
                const u64 write_ms = armTicksToNs(m_write_ticks) / 1'000'000ull;
                HAZE_LOG("  file writer: %llu KiB in %llu ms (%llu KiB/s); %u card writes, %llu ms on the card (%llu KiB/s), longest %llu ms; "
                         "file grown %u times, %llu ms; USB waited %u times for a free slot, %llu ms",
                         static_cast<unsigned long long>(m_bytes / 1024), static_cast<unsigned long long>(total_ms),
                         static_cast<unsigned long long>(total_ms != 0 ? m_bytes / 1024 * 1000 / total_ms : 0),
                         m_writes, static_cast<unsigned long long>(write_ms),
                         static_cast<unsigned long long>(write_ms != 0 ? m_bytes / 1024 * 1000 / write_ms : 0),
                         static_cast<unsigned long long>(armTicksToNs(m_max_write_ticks) / 1'000'000ull),
                         m_grows, static_cast<unsigned long long>(armTicksToNs(m_grow_ticks) / 1'000'000ull),
                         m_waits, static_cast<unsigned long long>(armTicksToNs(m_wait_ticks) / 1'000'000ull));
            }

            static void ThreadEntry(void *arg) {
                static_cast<OverlappedFileWriter *>(arg)->WriterLoop();
            }

            void WriterLoop() {
                mutexLock(std::addressof(m_mutex));
                while (true) {
                    while (m_pending == 0 && !m_stop) {
                        condvarWait(std::addressof(m_cond), std::addressof(m_mutex));
                    }
                    if (R_FAILED(m_result) || m_pending == 0) {
                        /* A write failed, or stopped with nothing left. */
                        break;
                    }

                    /* Take this slot and any that follow it in memory and in the file. */
                    const Slot first = m_slots[m_write_index];
                    u64 size = first.size;
                    int count = 1;
                    while (count < m_pending && count < m_max_merge) {
                        const int prev = (m_write_index + count - 1) % m_num_slots;
                        const int next = (m_write_index + count) % m_num_slots;
                        if (m_slots[next].buffer != m_slots[prev].buffer + m_slots[prev].size ||
                            m_slots[next].offset != m_slots[prev].offset + m_slots[prev].size) {
                            break;
                        }
                        size += m_slots[next].size;
                        count++;
                    }

                    /* A batch that is still short and could still grow (every handed-over slot is in
                     * it): wait for more. At most m_max_merge (a quarter of the ring) is held back,
                     * so USB always has free slots meanwhile. */
                    if (count < m_max_merge && count == m_pending && first.size == FsBufferSize &&
                        m_slots[(m_write_index + count - 1) % m_num_slots].size == FsBufferSize &&
                        m_write_index + count < m_num_slots && !m_stop && !m_draining && R_SUCCEEDED(m_result)) {
                        condvarWait(std::addressof(m_cond), std::addressof(m_mutex));
                        continue;
                    }
                    mutexUnlock(std::addressof(m_mutex));

                    const Result rc = this->WriteAt(first.offset, first.buffer, size);

                    mutexLock(std::addressof(m_mutex));
                    if (R_FAILED(rc)) {
                        m_result = rc;
                    }
                    m_write_index = (m_write_index + count) % m_num_slots;
                    m_pending -= count;
                    condvarWakeAll(std::addressof(m_cond));
                }
                mutexUnlock(std::addressof(m_mutex));
            }

            void Stop() {
                if (!m_threaded) {
                    return;
                }

                mutexLock(std::addressof(m_mutex));
                m_stop = true;
                condvarWakeAll(std::addressof(m_cond));
                mutexUnlock(std::addressof(m_mutex));

                threadWaitForExit(std::addressof(m_thread));
                threadClose(std::addressof(m_thread));
                m_threaded = false;
            }
        public:
            /* expected_size: bytes the host said it will send; a transfer that fits in one slot
             * gains nothing from a thread, so it is written in place. grow_ahead: the host gave no
             * size (expected_size is only an upper guess), so the file is grown in GrowSteps. */
            explicit OverlappedFileWriter(FsFile *file, u8 *static_buffer, u64 expected_size, bool grow_ahead = false)
                : m_file(file), m_slots(s_slot_storage), m_num_slots(1), m_max_merge(1), m_heap_slots(false), m_ring(),
                  m_mutex(), m_cond(), m_fill_index(0), m_write_index(0), m_pending(0), m_stop(false), m_draining(false),
                  m_result(ResultSuccess()), m_thread(), m_threaded(false), m_grow(grow_ahead), m_allocated(0),
                  m_start_tick(armGetSystemTick()), m_bytes(0), m_write_ticks(0), m_max_write_ticks(0), m_writes(0),
                  m_grow_ticks(0), m_grows(0), m_wait_ticks(0), m_waits(0)
            {
                mutexInit(std::addressof(m_mutex));
                condvarInit(std::addressof(m_cond));

                m_slots[0].buffer = static_buffer;

                if (expected_size <= FsBufferSize) {
                    return;
                }

                /* Up to upload_buffer_mb in config.ini (0: none), and no bigger than the transfer
                 * needs, rounded up to the heap granularity. */
                const size_t limit = std::min<size_t>(static_cast<size_t>(settings::Get().upload_buffer_mb) * 1_MB, RingMaxSize);
                size_t want = limit;
                while (want > RingMinSize && want / 2 >= expected_size) {
                    want /= 2;
                }

                if (u8 *ring = limit >= RingMinSize ? m_ring.Borrow(want) : nullptr; ring != nullptr) {
                    m_num_slots = static_cast<int>(m_ring.GetSize() / FsBufferSize);
                    for (int i = 0; i < m_num_slots; i++) {
                        m_slots[i].buffer = ring + i * FsBufferSize;
                    }
                    m_max_merge = std::clamp<int>(m_num_slots / 4, 1, MaxWriteSize / FsBufferSize);
                } else {
                    /* Take what the heap can spare, up to MaxHeapSlots. */
                    m_heap_slots = true;
                    for (int i = 1; i <= MaxHeapSlots; i++) {
                        m_slots[i].buffer = static_cast<u8 *>(memalign(0x1000, FsBufferSize));
                        if (m_slots[i].buffer == nullptr) {
                            break;
                        }
                        m_num_slots++;
                    }
                }

                if (m_num_slots < 2) {
                    return;
                }

                /* The writer runs at the caller's priority: overlap, not precedence. */
                s32 priority = 0x2C;
                svcGetThreadPriority(std::addressof(priority), CUR_THREAD_HANDLE);

                if (R_SUCCEEDED(pluginThreadCreate(std::addressof(m_thread), ThreadEntry, this, nullptr, ThreadStackSize, priority))) {
                    if (R_SUCCEEDED(threadStart(std::addressof(m_thread)))) {
                        m_threaded = true;
                    } else {
                        threadClose(std::addressof(m_thread));
                    }
                }

                if (!m_threaded) {
                    /* Serial after all: back to the static buffer alone. */
                    this->ReleaseSlots();
                    m_slots[0].buffer = static_buffer;
                    m_num_slots = 1;
                }

                HAZE_LOG("  file writer: %d slots of %u KiB, heap borrowed %zu KiB (asked %zu, %zu KiB free before), %s", m_num_slots,
                         static_cast<u32>(FsBufferSize / 1024), m_ring.GetSize() / 1024, want / 1024, memory::SystemFree() / 1024 + m_ring.GetSize() / 1024,
                         m_threaded ? "threaded" : "serial");
            }

            void ReleaseSlots() {
                if (m_heap_slots) {
                    for (int i = 1; i <= MaxHeapSlots; i++) {
                        if (m_slots[i].buffer != nullptr) {
                            free(m_slots[i].buffer);
                            m_slots[i].buffer = nullptr;
                        }
                    }
                    m_heap_slots = false;
                }
                m_ring.Return();
            }

            ~OverlappedFileWriter() {
                /* On an early exit (USB error, stop request) the writer finishes the slots already
                 * handed over, then stops. */
                this->Stop();
                this->ReleaseSlots();
                this->LogStats();
            }

            OverlappedFileWriter(const OverlappedFileWriter &) = delete;
            OverlappedFileWriter &operator=(const OverlappedFileWriter &) = delete;

            /* The slot to receive the next FsBufferSize bytes into. Waits while all slots are
             * still being written; fails if a write already failed. */
            Result AcquireBuffer(u8 **out_buffer) {
                if (!m_threaded) {
                    *out_buffer = m_slots[0].buffer;
                    R_SUCCEED();
                }

                mutexLock(std::addressof(m_mutex));
                if (m_pending == m_num_slots && R_SUCCEEDED(m_result)) {
                    const u64 wait_start = armGetSystemTick();
                    while (m_pending == m_num_slots && R_SUCCEEDED(m_result)) {
                        condvarWait(std::addressof(m_cond), std::addressof(m_mutex));
                    }
                    m_wait_ticks += armGetSystemTick() - wait_start;
                    m_waits++;
                }
                const Result rc = m_result;
                const int index = m_fill_index;
                mutexUnlock(std::addressof(m_mutex));

                R_TRY(rc);

                *out_buffer = m_slots[index].buffer;
                R_SUCCEED();
            }

            /* Hands the slot from AcquireBuffer to the writer: size bytes at offset. */
            Result Submit(s64 offset, u32 size) {
                if (!m_threaded) {
                    R_SUCCEED_IF(size == 0);
                    R_RETURN(this->WriteAt(offset, m_slots[0].buffer, size));
                }

                mutexLock(std::addressof(m_mutex));
                const Result rc = m_result;
                if (R_SUCCEEDED(rc) && size != 0) {
                    m_slots[m_fill_index].offset = offset;
                    m_slots[m_fill_index].size   = size;
                    m_fill_index = (m_fill_index + 1) % m_num_slots;
                    m_pending++;
                    condvarWakeAll(std::addressof(m_cond));
                }
                mutexUnlock(std::addressof(m_mutex));

                R_RETURN(rc);
            }

            /* Waits for every handed-over slot to be written; the first write error, if any. */
            Result Finish() {
                if (!m_threaded) {
                    R_SUCCEED();
                }

                mutexLock(std::addressof(m_mutex));
                m_draining = true;
                condvarWakeAll(std::addressof(m_cond));
                while (m_pending != 0 && R_SUCCEEDED(m_result)) {
                    condvarWait(std::addressof(m_cond), std::addressof(m_mutex));
                }
                const Result rc = m_result;
                mutexUnlock(std::addressof(m_mutex));

                this->Stop();

                R_RETURN(rc);
            }
    };

}
