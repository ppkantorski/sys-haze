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
#include <plugin_cores.h>

namespace haze {

    /* Sends a file to the host with the SD reads on a second thread, so that the card reads the
     * next part while USB sends the last one (one after the other, each waited for the other).
     * The counterpart of OverlappedFileWriter: a ring of FsBufferSize slots, which the reader
     * thread fills in file order and the USB side empties.
     *
     * The ring is borrowed for the transfer (memory::BorrowedRing), at most MaxRingSize and no
     * more than upload_buffer_mb. Without it (a small file, 0 in config.ini, no memory, no
     * thread) every Next reads at once into the static buffer, as before. */
    class FileReadAhead {
        private:
            /* USB takes the data at a steady pace, so unlike for writes a deep ring gains nothing */
            static constexpr size_t MaxRingSize     = 8_MB;
            static constexpr size_t MinThreadedSize = 2_MB;   /* smaller: not worth a thread */
            static constexpr int MaxSlots           = MaxRingSize / FsBufferSize;
            static constexpr int MaxMerge           = 2_MB / FsBufferSize;   /* one card read */
            static constexpr size_t ThreadStackSize = 16_KB;
        private:
            FsFile *m_file;
            u8 *m_static_buffer;
            u8 *m_buffer;       /* the ring */
            int m_num_slots;
            s64 m_offset;       /* next to read from the card (the reader thread's, when there is one) */
            s64 m_end;
            memory::BorrowedRing m_ring;

            /* Guarded by m_mutex. */
            Mutex m_mutex;
            CondVar m_cond;
            u32 m_sizes[MaxSlots];
            int m_fill_index;   /* next slot the reader fills */
            int m_send_index;   /* next slot USB sends */
            int m_filled;       /* slots read and not yet given back (the one being sent included) */
            bool m_holding;     /* USB is sending m_send_index */
            bool m_stop;
            bool m_done;        /* nothing more to read (the end, or an error) */
            Result m_result;

            Thread m_thread;
            bool m_threaded;

            /* For the transfer log */
            u64 m_start_tick;
            u64 m_bytes;
            u64 m_read_ticks;
            u64 m_wait_ticks;
        private:
            Result ReadAt(u8 *buffer, u64 size, u64 *out_read) {
                const u64 start = armGetSystemTick();
                const Result rc = fsFileRead(m_file, m_offset, buffer, size, FsReadOption_None, out_read);
                m_read_ticks += armGetSystemTick() - start;
                if (R_FAILED(rc)) {
                    HAZE_LOG("  file read of %llu bytes at offset %lld failed: %s", static_cast<unsigned long long>(size),
                             static_cast<long long>(m_offset), mtplog::ResultText(rc.GetValue()).text);
                    R_THROW(rc);
                }
                m_offset += *out_read;
                m_bytes  += *out_read;
                R_SUCCEED();
            }

            static void ThreadEntry(void *arg) {
                static_cast<FileReadAhead *>(arg)->ReaderLoop();
            }

            void ReaderLoop() {
                mutexLock(std::addressof(m_mutex));
                while (!m_stop && m_offset < m_end) {
                    if (m_filled == m_num_slots) {
                        condvarWait(std::addressof(m_cond), std::addressof(m_mutex));
                        continue;
                    }

                    /* The free slots that follow each other in memory, as one read. The first read
                     * is a single slot, so that USB starts at once. */
                    int count = std::min({ m_num_slots - m_filled, m_num_slots - m_fill_index, MaxMerge });
                    if (m_offset == m_first_offset) {
                        count = 1;
                    }
                    const int first = m_fill_index;
                    mutexUnlock(std::addressof(m_mutex));

                    const u64 want = std::min<u64>(count * FsBufferSize, m_end - m_offset);
                    u64 got = 0;
                    const Result rc = this->ReadAt(m_buffer + first * FsBufferSize, want, std::addressof(got));

                    mutexLock(std::addressof(m_mutex));
                    if (R_FAILED(rc)) {
                        m_result = rc;
                        break;
                    }
                    for (u64 left = got; left != 0; ) {
                        const u32 size = static_cast<u32>(std::min<u64>(left, FsBufferSize));
                        m_sizes[m_fill_index] = size;
                        m_fill_index = (m_fill_index + 1) % m_num_slots;
                        m_filled++;
                        left -= size;
                    }
                    condvarWakeAll(std::addressof(m_cond));
                    if (got < want) {
                        break;   /* (the file ended early) */
                    }
                }
                m_done = true;
                condvarWakeAll(std::addressof(m_cond));
                mutexUnlock(std::addressof(m_mutex));
            }

            s64 m_first_offset;
        public:
            /* Sends the bytes from offset to offset + size of the file. */
            explicit FileReadAhead(FsFile *file, u8 *static_buffer, s64 offset, s64 size)
                : m_file(file), m_static_buffer(static_buffer), m_buffer(nullptr), m_num_slots(0), m_offset(offset), m_end(offset + size),
                  m_ring(), m_mutex(), m_cond(), m_sizes(), m_fill_index(0), m_send_index(0), m_filled(0), m_holding(false),
                  m_stop(false), m_done(false), m_result(ResultSuccess()), m_thread(), m_threaded(false),
                  m_start_tick(armGetSystemTick()), m_bytes(0), m_read_ticks(0), m_wait_ticks(0), m_first_offset(offset)
            {
                mutexInit(std::addressof(m_mutex));
                condvarInit(std::addressof(m_cond));

                const size_t limit = std::min<size_t>(static_cast<size_t>(settings::Get().upload_buffer_mb) * 1_MB, MaxRingSize);
                if (size <= static_cast<s64>(MinThreadedSize) || limit < memory::BorrowedRing::MinSize) {
                    return;
                }
                size_t want = limit;
                while (want > memory::BorrowedRing::MinSize && want / 2 >= static_cast<u64>(size)) {
                    want /= 2;
                }
                m_buffer = m_ring.Borrow(want);
                if (m_buffer == nullptr) {
                    return;
                }
                m_num_slots = static_cast<int>(m_ring.GetSize() / FsBufferSize);

                /* At the caller's priority: overlap, not precedence. */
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
                    m_ring.Return();
                }
            }

            ~FileReadAhead() {
                /* On an early exit (USB error, stop request) too: the read under way ends first,
                 * then the memory goes back. */
                if (m_threaded) {
                    mutexLock(std::addressof(m_mutex));
                    m_stop = true;
                    condvarWakeAll(std::addressof(m_cond));
                    mutexUnlock(std::addressof(m_mutex));
                    threadWaitForExit(std::addressof(m_thread));
                    threadClose(std::addressof(m_thread));
                }
                const size_t borrowed = m_ring.GetSize();
                m_ring.Return();

                if (mtplog::IsOpen() && m_bytes != 0) {
                    const u64 total_ms = armTicksToNs(armGetSystemTick() - m_start_tick) / 1'000'000ull;
                    HAZE_LOG("  file reader (%s, %zu KiB borrowed): %llu KiB in %llu ms (%llu KiB/s); %llu ms on the card, USB waited %llu ms for it",
                             m_threaded ? "read ahead" : "serial", borrowed / 1024, static_cast<unsigned long long>(m_bytes / 1024),
                             static_cast<unsigned long long>(total_ms),
                             static_cast<unsigned long long>(total_ms != 0 ? m_bytes / 1024 * 1000 / total_ms : 0),
                             static_cast<unsigned long long>(armTicksToNs(m_read_ticks) / 1'000'000ull),
                             static_cast<unsigned long long>(armTicksToNs(m_wait_ticks) / 1'000'000ull));
                }
            }

            FileReadAhead(const FileReadAhead &) = delete;
            FileReadAhead &operator=(const FileReadAhead &) = delete;

            /* The next part of the file (up to FsBufferSize), the caller's until the next call.
             * Size 0: the end. A read error comes once everything read before it was given out. */
            Result Next(const u8 **out_buffer, u32 *out_size) {
                *out_buffer = m_static_buffer;
                *out_size   = 0;

                if (!m_threaded) {
                    R_SUCCEED_IF(m_done || m_offset >= m_end);
                    const u64 want = std::min<u64>(FsBufferSize, m_end - m_offset);
                    u64 got = 0;
                    R_TRY(this->ReadAt(m_static_buffer, want, std::addressof(got)));
                    m_done    = got < want;
                    *out_size = static_cast<u32>(got);
                    R_SUCCEED();
                }

                mutexLock(std::addressof(m_mutex));
                if (m_holding) {
                    /* The slot from the last call is free again. */
                    m_holding    = false;
                    m_send_index = (m_send_index + 1) % m_num_slots;
                    m_filled--;
                    condvarWakeAll(std::addressof(m_cond));
                }
                if (m_filled == 0 && !m_done) {
                    const u64 wait_start = armGetSystemTick();
                    while (m_filled == 0 && !m_done) {
                        condvarWait(std::addressof(m_cond), std::addressof(m_mutex));
                    }
                    m_wait_ticks += armGetSystemTick() - wait_start;
                }
                Result rc = ResultSuccess();
                if (m_filled != 0) {
                    *out_buffer = m_buffer + m_send_index * FsBufferSize;
                    *out_size   = m_sizes[m_send_index];
                    m_holding   = true;
                } else {
                    rc = m_result;
                }
                mutexUnlock(std::addressof(m_mutex));

                R_RETURN(rc);
            }
    };

}
