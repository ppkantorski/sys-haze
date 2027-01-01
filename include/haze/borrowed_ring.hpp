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

#if defined(__SWITCH2__)
extern "C" {
    /* libnx's heap request (main.cpp) and newlib's heap end, set by __libnx_initheap. */
    extern size_t __nx_heap_size;
    extern char *fake_heap_end;
}
#endif

namespace haze::memory {

    /* Never borrowed: the system keeps at least this much memory free. */
    constexpr size_t ReserveSize = 8_MB;

    /* System memory free now, as the overlay shows it. 0 if unknown.
     * Switch 1: the System pool (svcGetSystemInfo, in sys-haze.json).
     * Switch 2: svcGetSystemInfo is not in the plugin policy: the process's total (what it
     * uses plus what is still free in the resource limit it shares with the system services)
     * less what it uses. */
    inline size_t SystemFree() {
        u64 total = 0, used = 0;
#if defined(__SWITCH2__)
        if (R_FAILED(svcGetInfo(std::addressof(total), InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0)) ||
            R_FAILED(svcGetInfo(std::addressof(used), InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0))) {
            return 0;
        }
#else
        if (R_FAILED(svcGetSystemInfo(std::addressof(total), 0, INVALID_HANDLE, 2)) ||
            R_FAILED(svcGetSystemInfo(std::addressof(used), 1, INVALID_HANDLE, 2))) {
            return 0;
        }
#endif
        return total > used ? static_cast<size_t>(total - used) : 0;
    }

    /* Buffers for one file transfer, borrowed from the kernel heap and given back when it ends
     * (see OverlappedFileWriter and FileReadAhead). One at a time. */
    class BorrowedRing {
        public:
            static constexpr size_t MinSize = 2_MB;  /* the kernel's heap granularity */
        private:
            size_t m_size = 0;   /* the heap has grown by this much */
        private:
            /* The most that may be borrowed now: what is free less the reserve, in whole heap steps. */
            static size_t BorrowLimit() {
                const size_t free = memory::SystemFree();
                if (free <= memory::ReserveSize + MinSize) {
                    return 0;
                }
                return (free - memory::ReserveSize) / MinSize * MinSize;
            }
        public:
            size_t GetSize() const { return m_size; }

#if defined(__SWITCH2__)
            /* Grows the heap past newlib's end; returns the new space, or nullptr. */
            u8 *Borrow(size_t want) {
                if (envHasHeapOverride() || __nx_heap_size == 0 || fake_heap_end == nullptr) {
                    return nullptr;
                }

                const size_t limit = BorrowLimit();
                for (size_t size = want; size >= MinSize; size /= 2) {
                    if (size > limit) {
                        continue;
                    }
                    void *base = nullptr;
                    if (R_FAILED(svcSetHeapSize(std::addressof(base), __nx_heap_size + size))) {
                        continue;
                    }

                    /* The heap grows in place; make sure the new space is right after newlib's. */
                    if (static_cast<char *>(base) + __nx_heap_size != fake_heap_end) {
                        svcSetHeapSize(std::addressof(base), __nx_heap_size);
                        return nullptr;
                    }

                    m_size = size;
                    return reinterpret_cast<u8 *>(fake_heap_end);
                }

                return nullptr;
            }

            void Return() {
                if (m_size != 0) {
                    void *base = nullptr;
                    svcSetHeapSize(std::addressof(base), __nx_heap_size);
                    m_size = 0;
                }
            }
#else
            /* The kernel heap, unused otherwise (newlib's heap is main.cpp's static array). */
            u8 *Borrow(size_t want) {
                const size_t limit = BorrowLimit();
                for (size_t size = want; size >= MinSize; size /= 2) {
                    if (size > limit) {
                        continue;
                    }
                    void *base = nullptr;
                    if (R_SUCCEEDED(svcSetHeapSize(std::addressof(base), size))) {
                        m_size = size;
                        return static_cast<u8 *>(base);
                    }
                }
                return nullptr;
            }

            void Return() {
                if (m_size != 0) {
                    void *base = nullptr;
                    svcSetHeapSize(std::addressof(base), 0);
                    m_size = 0;
                }
            }
#endif
    };

}
