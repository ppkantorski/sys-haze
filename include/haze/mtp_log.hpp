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

#include <switch.h>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <sys/stat.h>

/* Transfer log, for finding out why a host fails to talk to sys-haze.
 *
 * Off unless sdmc:/config/sys-haze/mtp.log exists when sys-haze starts: creating that file
 * (empty) turns it on, deleting it turns it off. Each start then keeps the last run's log as
 * mtp.prev.log and writes a new mtp.log: every USB transfer (direction, size asked for, size
 * moved, time, result), every container header received, every command with its parameters,
 * every response and event, how each data phase ended, file errors and link changes, each
 * line stamped with milliseconds since boot.
 *
 * The file is flushed before sys-haze waits on USB, so a transfer that hangs still leaves
 * every line before it on the card. Logging stops at MaxSize. */
namespace haze::mtplog {

    constexpr const char *LogPath   = "sdmc:/config/sys-haze/mtp.log";
    constexpr const char *PrevPath  = "sdmc:/config/sys-haze/mtp.prev.log";
    constexpr long MaxSize          = 32 * 1024 * 1024;

    struct State {
        FILE *file;
        Mutex mutex;
        long size;
        bool dirty;
        bool tried;
        bool capped;
    };

    inline State &GetState() {
        static constinit State s_state = {};
        return s_state;
    }

    /* Once per process: when mtp.log exists, keeps it as mtp.prev.log and starts a new one. */
    inline void Open() {
        State &s = GetState();
        mutexLock(std::addressof(s.mutex));
        if (!s.tried) {
            s.tried = true;
            struct stat st;
            if (stat(LogPath, std::addressof(st)) == 0) {
                remove(PrevPath);
                rename(LogPath, PrevPath);
                s.file = fopen(LogPath, "w");
            }
        }
        mutexUnlock(std::addressof(s.mutex));
    }

    inline bool IsOpen() {
        return GetState().file != nullptr;
    }

    inline void VWrite(const char *format, va_list args) {
        State &s = GetState();
        if (s.file == nullptr) {
            return;
        }

        mutexLock(std::addressof(s.mutex));
        if (!s.capped) {
            const unsigned long long ms = armTicksToNs(armGetSystemTick()) / 1'000'000ull;
            int written = fprintf(s.file, "[%9llu] ", ms);
            written += vfprintf(s.file, format, args);
            written += fputs("\n", s.file) >= 0 ? 1 : 0;
            s.size += written > 0 ? written : 0;
            s.dirty = true;
            if (s.size >= MaxSize) {
                fputs("log size limit reached, logging stopped\n", s.file);
                s.capped = true;
                fflush(s.file);
                s.dirty = false;
            }
        }
        mutexUnlock(std::addressof(s.mutex));
    }

    inline void Write(const char *format, ...) __attribute__((format(printf, 1, 2)));
    inline void Write(const char *format, ...) {
        va_list args;
        va_start(args, format);
        VWrite(format, args);
        va_end(args);
    }

    /* Puts what was written on the card. Called before every wait on USB. */
    inline void Flush() {
        State &s = GetState();
        if (s.file == nullptr || !s.dirty) {
            return;
        }

        mutexLock(std::addressof(s.mutex));
        if (s.dirty) {
            fflush(s.file);
            s.dirty = false;
        }
        mutexUnlock(std::addressof(s.mutex));
    }

    /* Up to max bytes as hex, for a line of the log. out must hold 3 * max + 1. */
    inline const char *Hex(char *out, const void *data, size_t size, size_t max) {
        static constexpr char Digits[] = "0123456789abcdef";
        const u8 *bytes = static_cast<const u8 *>(data);
        const size_t count = size < max ? size : max;
        size_t at = 0;
        for (size_t i = 0; i < count; i++) {
            if (i != 0) {
                out[at++] = ' ';
            }
            out[at++] = Digits[bytes[i] >> 4];
            out[at++] = Digits[bytes[i] & 0xF];
        }
        out[at] = '\0';
        return out;
    }

}

/* The arguments are only evaluated while the log is on. */
#define HAZE_LOG(...)                               \
    do {                                            \
        if (::haze::mtplog::IsOpen()) {             \
            ::haze::mtplog::Write(__VA_ARGS__);     \
        }                                           \
    } while (0)
