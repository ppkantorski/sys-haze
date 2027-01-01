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
 * Off unless sdmc:/config/sys-haze/logging.flag exists: creating that file (empty) turns it
 * on, deleting it turns it off, at sys-haze's start or the next time a host connects. Everything goes to one file,
 * sdmc:/config/sys-haze/log.txt. Each start appends a header line with the version, so a
 * reboot after a hang keeps the log of the run that hung. The log records every USB transfer
 * (direction, size asked for, size moved, time, result), every container header received,
 * every command and response by name with its parameters, every event, how each data phase
 * ended, file errors and link changes, each line stamped with milliseconds since boot.
 *
 * The file is flushed before sys-haze waits for the host's next request, so a hang still leaves
 * every line before it on the card. Within a transfer's data it is flushed at most every
 * FlushIntervalNs: a flush per USB transfer waited behind the file data going to the card,
 * and slowed the copy being logged to a quarter of its speed. A log that has grown past ResetSize is started over at
 * the next start, and logging stops at MaxSize, so the file cannot fill the card. */
namespace haze::mtplog {

    constexpr const char *FlagPath  = "sdmc:/config/sys-haze/logging.flag";
    constexpr const char *LogPath   = "sdmc:/config/sys-haze/log.txt";
    constexpr long ResetSize        = 16 * 1024 * 1024;
    constexpr long MaxSize          = 32 * 1024 * 1024;
    constexpr s64 FlushIntervalNs   = 500'000'000;
    constexpr size_t FileBufferSize = 64 * 1024;

    struct State {
        FILE *file;
        Mutex mutex;
        long size;
        bool dirty;
        u64 last_flush_tick;
        bool tried;
        bool capped;
    };

    inline State &GetState() {
        static constinit State s_state = {};
        return s_state;
    }

    /* Once per process: when logging.flag exists, opens log.txt and appends a header for this run. */
    inline void Open() {
        State &s = GetState();
        mutexLock(std::addressof(s.mutex));
        if (!s.tried) {
            s.tried = true;
            struct stat st;
            if (stat(FlagPath, std::addressof(st)) == 0) {
                const bool reset = stat(LogPath, std::addressof(st)) == 0 && st.st_size >= ResetSize;
                s.file = fopen(LogPath, reset ? "w" : "a");
                if (s.file != nullptr) {
                    /* Lines go to the card in large pieces (between flushes). */
                    setvbuf(s.file, nullptr, _IOFBF, FileBufferSize);
                    fseek(s.file, 0, SEEK_END);
                    s.size = ftell(s.file);
                    const unsigned long long ms = armTicksToNs(armGetSystemTick()) / 1'000'000ull;
                    const int written = fprintf(s.file, "%s==== sys-haze %s started, %llu ms after boot%s ====\n",
                                                s.size > 0 ? "\n" : "", HAZE_VERSION, ms,
                                                reset ? " (previous log was over 16 MB and was cleared)" : "");
                    s.size += written > 0 ? written : 0;
                    s.dirty = true;
                }
            }
        }
        mutexUnlock(std::addressof(s.mutex));
    }

    /* At each session open: logging.flag made or deleted since (the overlay's switch) takes
     * effect for the next connection, without restarting sys-haze. */
    inline void Refresh() {
        State &s = GetState();
        struct stat st;
        const bool wanted = stat(FlagPath, std::addressof(st)) == 0;

        mutexLock(std::addressof(s.mutex));
        if (!wanted && s.file != nullptr) {
            const unsigned long long ms = armTicksToNs(armGetSystemTick()) / 1'000'000ull;
            fprintf(s.file, "[%9llu] logging.flag removed: logging stopped\n", ms);
            fclose(s.file);
            s.file   = nullptr;
            s.size   = 0;
            s.dirty  = false;
            s.capped = false;
        }
        const bool open_now = wanted && s.file == nullptr;
        if (open_now) {
            s.tried = false;
        }
        mutexUnlock(std::addressof(s.mutex));

        if (open_now) {
            Open();
        }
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
                fputs("log.txt reached 32 MB, logging stopped for this run\n", s.file);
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
            s.last_flush_tick = armGetSystemTick();
        }
        mutexUnlock(std::addressof(s.mutex));
    }

    /* Flush, unless the last one was less than FlushIntervalNs ago. For transfers inside a data phase. */
    inline void FlushPeriodic() {
        State &s = GetState();
        if (s.file == nullptr || !s.dirty) {
            return;
        }
        if (armTicksToNs(armGetSystemTick() - s.last_flush_tick) < static_cast<u64>(FlushIntervalNs)) {
            return;
        }
        Flush();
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

    /* A result as "ok" or in the 2XXX-YYYY form the console shows, with its raw value. */
    struct ResultString {
        char text[32];
    };

    inline ResultString ResultText(u32 value) {
        ResultString out;
        if (value == 0) {
            std::snprintf(out.text, sizeof(out.text), "ok");
        } else {
            std::snprintf(out.text, sizeof(out.text), "%04u-%04u (0x%x)", 2000 + (value & 0x1FF), (value >> 9) & 0x1FFF, value);
        }
        return out;
    }

    inline const char *OperationName(u16 code) {
        switch (code) {
            case 0x1001: return "GetDeviceInfo";
            case 0x1002: return "OpenSession";
            case 0x1003: return "CloseSession";
            case 0x1004: return "GetStorageIds";
            case 0x1005: return "GetStorageInfo";
            case 0x1006: return "GetNumObjects";
            case 0x1007: return "GetObjectHandles";
            case 0x1008: return "GetObjectInfo";
            case 0x1009: return "GetObject";
            case 0x100a: return "GetThumb";
            case 0x100b: return "DeleteObject";
            case 0x100c: return "SendObjectInfo";
            case 0x100d: return "SendObject";
            case 0x1014: return "GetDevicePropDesc";
            case 0x1015: return "GetDevicePropValue";
            case 0x1016: return "SetDevicePropValue";
            case 0x1019: return "MoveObject";
            case 0x101a: return "CopyObject";
            case 0x101b: return "GetPartialObject";
            case 0x95c1: return "GetPartialObject64";
            case 0x95c2: return "SendPartialObject";
            case 0x95c3: return "TruncateObject";
            case 0x95c4: return "BeginEditObject";
            case 0x95c5: return "EndEditObject";
            case 0x9801: return "GetObjectPropsSupported";
            case 0x9802: return "GetObjectPropDesc";
            case 0x9803: return "GetObjectPropValue";
            case 0x9804: return "SetObjectPropValue";
            case 0x9805: return "GetObjectPropList";
            case 0x9806: return "SetObjectPropList";
            case 0x9808: return "SendObjectPropList";
            case 0x9810: return "GetObjectReferences";
            case 0x9811: return "SetObjectReferences";
            default:     return "unknown operation";
        }
    }

    inline const char *ResponseName(u16 code) {
        switch (code) {
            case 0x2001: return "Ok";
            case 0x2002: return "GeneralError";
            case 0x2003: return "SessionNotOpen";
            case 0x2004: return "InvalidTransactionId";
            case 0x2005: return "OperationNotSupported";
            case 0x2006: return "ParameterNotSupported";
            case 0x2007: return "IncompleteTransfer";
            case 0x2008: return "InvalidStorageId";
            case 0x2009: return "InvalidObjectHandle";
            case 0x200c: return "StoreFull";
            case 0x200d: return "ObjectWriteProtected";
            case 0x200e: return "StoreReadOnly";
            case 0x200f: return "AccessDenied";
            case 0x2019: return "DeviceBusy";
            case 0x201a: return "InvalidParentObject";
            case 0x201d: return "InvalidParameter";
            case 0x201e: return "SessionAlreadyOpened";
            case 0x201f: return "TransactionCanceled";
            case 0xa801: return "InvalidObjectPropCode";
            case 0xa802: return "InvalidObjectPropFormat";
            case 0xa803: return "InvalidObjectPropValue";
            case 0xa809: return "ObjectTooLarge";
            case 0xa80a: return "ObjectPropNotSupported";
            default:     return "unknown response";
        }
    }

    inline const char *EventName(u16 code) {
        switch (code) {
            case 0x4002: return "ObjectAdded";
            case 0x4003: return "ObjectRemoved";
            case 0x4004: return "StoreAdded";
            case 0x4005: return "StoreRemoved";
            case 0x4007: return "ObjectInfoChanged";
            case 0x400a: return "StoreFull";
            case 0x400c: return "StorageInfoChanged";
            default:     return "unknown event";
        }
    }

}

/* The arguments are only evaluated while the log is on. */
#define HAZE_LOG(...)                               \
    do {                                            \
        if (::haze::mtplog::IsOpen()) {             \
            ::haze::mtplog::Write(__VA_ARGS__);     \
        }                                           \
    } while (0)
