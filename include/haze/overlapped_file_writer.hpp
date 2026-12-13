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
#include <malloc.h>

#if defined(__SWITCH2__)
extern "C" {
    /* libnx's heap request (main.cpp) and newlib's heap end, set by __libnx_initheap. */
    extern size_t __nx_heap_size;
    extern char *fake_heap_end;
}
#endif

namespace haze {

    /* Receives a host-to-device file transfer with the SD writes on a second thread, so that
     * USB keeps receiving while the card writes. A ring of FsBufferSize slots sits between the
     * two: the USB side fills a slot and hands it over, the writer thread writes it and gives
     * it back. When the card stalls (cluster allocation, the card's own housekeeping) USB goes
     * on filling free slots instead of stopping at once, so a deeper ring hides longer stalls.
     *
     * Switch 2: the ring is borrowed for the transfer by growing the process heap past what
     * newlib uses (up to RingMaxSize), and given back when the transfer ends, so the module
     * still sits at its 2 MiB heap when idle. Slots that are next to each other in the ring
     * and in the file go to the card as one write (up to MaxWriteSize).
     * Otherwise, and if the heap cannot grow: the static file_system_data_buffer plus up to two
     * heap slots. With no second slot or no thread, every Submit writes at once, as before. */
    class OverlappedFileWriter {
        private:
            static constexpr size_t RingMaxSize   = 16_MB;
            static constexpr size_t RingMinSize   = 2_MB;  /* the kernel's heap granularity */
            static constexpr size_t MaxWriteSize  = 2_MB;
            static constexpr int MaxHeapSlots     = 2;
            static constexpr int MaxSlots         = RingMaxSize / FsBufferSize;
            static constexpr size_t ThreadStackSize = 16_KB;

            static_assert(MaxSlots >= 1 + MaxHeapSlots);

            struct Slot {
                u8 *buffer;
                s64 offset;
                u32 size;
            };
        private:
            FsFile *m_file;
            Slot m_slots[MaxSlots];
            int m_num_slots;
            int m_max_merge;
            bool m_heap_slots;      /* slots 1.. came from malloc */
            size_t m_borrowed_size; /* heap grown by this much for the ring */

            /* Guarded by m_mutex. */
            Mutex m_mutex;
            CondVar m_cond;
            int m_fill_index;   /* next slot the USB side fills */
            int m_write_index;  /* next slot the writer writes */
            int m_pending;      /* slots handed over and not yet written */
            bool m_stop;
            Result m_result;

            Thread m_thread;
            bool m_threaded;
        private:
#if defined(__SWITCH2__)
            /* Grows the heap past newlib's end; returns the new space, or nullptr. */
            u8 *BorrowRing(size_t want) {
                if (envHasHeapOverride() || __nx_heap_size == 0 || fake_heap_end == nullptr) {
                    return nullptr;
                }

                for (size_t size = want; size >= RingMinSize; size /= 2) {
                    void *base = nullptr;
                    if (R_FAILED(svcSetHeapSize(std::addressof(base), __nx_heap_size + size))) {
                        continue;
                    }

                    /* The heap grows in place; make sure the new space is right after newlib's. */
                    if (static_cast<char *>(base) + __nx_heap_size != fake_heap_end) {
                        svcSetHeapSize(std::addressof(base), __nx_heap_size);
                        return nullptr;
                    }

                    m_borrowed_size = size;
                    return reinterpret_cast<u8 *>(fake_heap_end);
                }

                return nullptr;
            }

            void ReturnRing() {
                if (m_borrowed_size != 0) {
                    void *base = nullptr;
                    svcSetHeapSize(std::addressof(base), __nx_heap_size);
                    m_borrowed_size = 0;
                }
            }
#else
            u8 *BorrowRing(size_t) { return nullptr; }
            void ReturnRing() { }
#endif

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
                    mutexUnlock(std::addressof(m_mutex));

                    const Result rc = fsFileWrite(m_file, first.offset, first.buffer, size, FsWriteOption_None);

                    if (R_FAILED(rc)) {
                        HAZE_LOG("  file write of %llu bytes at offset %lld failed: %s", static_cast<unsigned long long>(size),
                                 static_cast<long long>(first.offset), mtplog::ResultText(rc.GetValue()).text);
                    }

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
             * gains nothing from a thread, so it is written in place. */
            explicit OverlappedFileWriter(FsFile *file, u8 *static_buffer, u64 expected_size)
                : m_file(file), m_slots(), m_num_slots(1), m_max_merge(1), m_heap_slots(false), m_borrowed_size(0),
                  m_mutex(), m_cond(), m_fill_index(0), m_write_index(0), m_pending(0), m_stop(false),
                  m_result(ResultSuccess()), m_thread(), m_threaded(false)
            {
                mutexInit(std::addressof(m_mutex));
                condvarInit(std::addressof(m_cond));

                m_slots[0].buffer = static_buffer;

                if (expected_size <= FsBufferSize) {
                    return;
                }

                /* No bigger than the transfer needs, rounded up to the heap granularity. */
                size_t want = RingMaxSize;
                while (want > RingMinSize && want / 2 >= expected_size) {
                    want /= 2;
                }

                if (u8 *ring = this->BorrowRing(want); ring != nullptr) {
                    m_num_slots = static_cast<int>(m_borrowed_size / FsBufferSize);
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

                if (R_SUCCEEDED(threadCreate(std::addressof(m_thread), ThreadEntry, this, nullptr, ThreadStackSize, priority, -2))) {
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

                HAZE_LOG("  file writer: %d slots of %u KiB, heap borrowed %zu KiB, %s", m_num_slots,
                         static_cast<u32>(FsBufferSize / 1024), m_borrowed_size / 1024, m_threaded ? "threaded" : "serial");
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
                this->ReturnRing();
            }

            ~OverlappedFileWriter() {
                /* On an early exit (USB error, stop request) the writer finishes the slots already
                 * handed over, then stops. */
                this->Stop();
                this->ReleaseSlots();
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
                while (m_pending == m_num_slots && R_SUCCEEDED(m_result)) {
                    condvarWait(std::addressof(m_cond), std::addressof(m_mutex));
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
                    const Result rc = fsFileWrite(m_file, offset, m_slots[0].buffer, size, FsWriteOption_None);
                    if (R_FAILED(rc)) {
                        HAZE_LOG("  file write of %u bytes at offset %lld failed: %s", size, static_cast<long long>(offset), mtplog::ResultText(rc.GetValue()).text);
                    }
                    R_RETURN(rc);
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
