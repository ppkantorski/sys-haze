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

#include <haze/async_usb_server.hpp>
#include <haze/common.hpp>
#include <haze/ptp.hpp>

namespace haze {

    class PtpDataBuilder final {
        private:
            AsyncUsbServer *m_server;
            u32 m_transmitted_size;
            u32 m_offset;
            u8 *m_data;
            bool m_disabled;
        private:
            Result Flush() {
                ON_SCOPE_EXIT {
                    m_transmitted_size += m_offset;
                    m_offset = 0;
                };

                /* If we're disabled, we have nothing to do. */
                R_SUCCEED_IF(m_disabled);

                /* Otherwise, we should write our buffered data. */
                R_RETURN(m_server->WritePacket(m_data, m_offset));
            }
        public:
            constexpr explicit PtpDataBuilder(void *data, AsyncUsbServer *server) : m_server(server),  m_transmitted_size(), m_offset(), m_data(static_cast<u8 *>(data)), m_disabled() { /* ... */ }

            Result Commit() {
                if (m_offset > 0) {
                    /* If there is remaining data left to write, write it now. */
                    R_TRY(this->Flush());
                }

                if (util::IsAligned(m_transmitted_size, PtpUsbBulkHighSpeedMaxPacketLength)) {
                    /* If the transmission size was a multiple of wMaxPacketSize, send a zero length packet. */
                    R_TRY(this->Flush());
                }

                R_SUCCEED();
            }

            Result AddBuffer(const u8 *buffer, u32 count) {
                while (count > 0) {
                    /* Calculate how many bytes we can write now. */
                    const u32 write_size = std::min<u32>(count, haze::UsbBulkPacketBufferSize - m_offset);

                    /* Write this number of bytes. */
                    std::memcpy(m_data + m_offset, buffer, write_size);
                    m_offset += write_size;
                    buffer += write_size;
                    count -= write_size;

                    /* If our buffer is full, flush it. */
                    if (m_offset == haze::UsbBulkPacketBufferSize) {
                        R_TRY(this->Flush());
                    }
                }

                R_SUCCEED();
            }

            template <typename T>
            Result Add(T value) {
                u8 bytes[sizeof(T)];

                std::memcpy(bytes, std::addressof(value), sizeof(T));

                R_RETURN(this->AddBuffer(bytes, sizeof(T)));
            }

            Result AddDataHeader(PtpUsbBulkContainer &request, u64 data_size) {
                /* 4 GiB or more (a concatenation file): 0xFFFFFFFF, as MTP has it; the host
                 * reads until the short packet that ends the transfer. */
                const u64 length = PtpUsbBulkHeaderLength + data_size;
                R_TRY(this->Add<u32>(length > 0xFFFFFFFFull ? 0xFFFFFFFFu : static_cast<u32>(length)));
                R_TRY(this->Add<u16>(PtpUsbBulkContainerType_Data));
                R_TRY(this->Add<u16>(request.code));
                R_TRY(this->Add<u32>(request.trans_id));

                R_SUCCEED();
            }

            Result AddResponseHeader(PtpUsbBulkContainer &request, PtpResponseCode code, u32 params_size) {
                R_TRY(this->Add<u32>(PtpUsbBulkHeaderLength + params_size));
                R_TRY(this->Add<u16>(PtpUsbBulkContainerType_Response));
                R_TRY(this->Add<u16>(code));
                R_TRY(this->Add<u32>(request.trans_id));

                R_SUCCEED();
            }

            template <typename F>
            Result WriteVariableLengthData(PtpUsbBulkContainer &request, F &&func) {
                HAZE_ASSERT(m_offset == 0 && m_transmitted_size == 0);

                /* Declare how many bytes the data will require to write. */
                u32 data_size = 0;
                {
                    /* Temporarily disable writing to calculate the size.*/
                    m_disabled = true;

                    ON_SCOPE_EXIT {
                        /* Report how many bytes were required. */
                        data_size = m_transmitted_size;

                        /* On exit, enable writing and reset sizes. */
                        m_transmitted_size = 0;
                        m_disabled = false;
                        m_offset = 0;
                    };

                    R_TRY(func());
                    R_TRY(this->Commit());
                }

                /* Actually copy and write the data. */
                R_TRY(this->AddDataHeader(request, data_size));
                R_TRY(func());
                R_TRY(this->Commit());

                /* We succeeded. */
                R_SUCCEED();
            }

            /* UTF-8 strings (file names from the SD card) are sent as UTF-16LE. */
            Result AddString(const char *str) {
                constexpr size_t MaxUnits = PtpStringMaxLength - 1;
                u16 units[MaxUnits];
                size_t n = 0;

                const u8 *p = reinterpret_cast<const u8 *>(str);
                while (*p != 0 && n < MaxUnits) {
                    u32 cp = 0xFFFD;
                    size_t used = 1;
                    const u8 c = p[0];

                    if (c < 0x80) {
                        cp = c;
                    } else if (c >= 0xC2 && c <= 0xDF && (p[1] & 0xC0) == 0x80) {
                        cp = ((c & 0x1Fu) << 6) | (p[1] & 0x3Fu);
                        used = 2;
                    } else if ((c & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
                        const u32 v = ((c & 0x0Fu) << 12) | ((p[1] & 0x3Fu) << 6) | (p[2] & 0x3Fu);
                        if (v >= 0x800 && !(v >= 0xD800 && v <= 0xDFFF)) { cp = v; used = 3; }
                    } else if ((c & 0xF8) == 0xF0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80 && (p[3] & 0xC0) == 0x80) {
                        const u32 v = ((c & 0x07u) << 18) | ((p[1] & 0x3Fu) << 12) | ((p[2] & 0x3Fu) << 6) | (p[3] & 0x3Fu);
                        if (v >= 0x10000 && v <= 0x10FFFF) { cp = v; used = 4; }
                    }

                    if (cp >= 0x10000) {
                        if (n + 2 > MaxUnits) { break; }   /* never split a surrogate pair */
                        const u32 v = cp - 0x10000;
                        units[n++] = static_cast<u16>(0xD800 + (v >> 10));
                        units[n++] = static_cast<u16>(0xDC00 + (v & 0x3FF));
                    } else {
                        units[n++] = static_cast<u16>(cp);
                    }
                    p += used;
                }

                if (n > 0) {
                    /* Length is padded by null terminator for non-empty strings. */
                    R_TRY(this->Add<u8>(static_cast<u8>(n + 1)));
                    for (size_t i = 0; i < n; i++) {
                        R_TRY(this->Add<u16>(units[i]));
                    }
                    R_TRY(this->Add<u16>(0));
                } else {
                    R_TRY(this->Add<u8>(0));
                }

                R_SUCCEED();
            }

            template <typename T>
            Result AddString(const T *str) {
                /* Use one less than the maximum string length for maximum length with null terminator. */
                const u8 len = static_cast<u8>(std::min<s32>(util::Strlen(str), PtpStringMaxLength - 1));

                if (len > 0) {
                    /* Length is padded by null terminator for non-empty strings. */
                    R_TRY(this->Add<u8>(len + 1));

                    for (size_t i = 0; i < len; i++) {
                        R_TRY(this->Add<u16>(str[i]));
                    }

                    R_TRY(this->Add<u16>(0));
                } else {
                    R_TRY(this->Add<u8>(len));
                }

                R_SUCCEED();
            }

            template <typename T>
            Result AddArray(const T *arr, u32 count) {
                R_TRY(this->Add<u32>(count));

                for (size_t i = 0; i < count; i++) {
                    R_TRY(this->Add<T>(arr[i]));
                }

                R_SUCCEED();
            }
    };

}
