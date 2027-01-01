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

    class PtpDataParser final {
        private:
            AsyncUsbServer *m_server;
            UsbIdleHandler *m_idle_handler;
            u32 m_received_size;
            u32 m_offset;
            u8 *m_data;
            u64 m_total_received;
            u32 m_container_length;
            bool m_short_transfer;
            bool m_eot;
        private:
            /* The data phase ends with a short transfer. When the container header gave the
             * phase's length, a short transfer before that length is only the host splitting its
             * writes (some hosts send the header, or each chunk of a file, as its own transfer),
             * so reading goes on until the whole length has arrived. */
            void UpdateEndOfTransmission() {
                m_eot = m_short_transfer && (m_container_length == 0 || m_total_received >= m_container_length);
            }

            Result Flush() {
                R_UNLESS(!m_eot, haze::ResultEndOfTransmission());

                m_received_size = 0;
                m_offset = 0;

                ON_SCOPE_EXIT {
                    const bool first = m_total_received == 0;

                    /* End of transmission occurs when receiving a bulk transfer less than the buffer size. */
                    /* PTP uses zero-length termination, so zero is a possible size to receive. */
                    m_total_received += m_received_size;
                    m_short_transfer = m_received_size < haze::UsbBulkPacketBufferSize;
                    this->UpdateEndOfTransmission();

                    if (mtplog::IsOpen()) {
                        this->LogReceived(first);
                    }
                };

                /* Only the very first packet (the next command) is waited for in idle mode. */
                if (auto * const idle_handler = m_idle_handler; idle_handler != nullptr) {
                    m_idle_handler = nullptr;
                    R_RETURN(m_server->ReadPacketWhileIdle(m_data, haze::UsbBulkPacketBufferSize, std::addressof(m_received_size), idle_handler));
                }

                R_RETURN(m_server->ReadPacket(m_data, haze::UsbBulkPacketBufferSize, std::addressof(m_received_size)));
            }
            /* What a receive brought, for the transfer log. */
            void LogReceived(bool first) const {
                if (first && m_received_size >= sizeof(PtpUsbBulkContainer)) {
                    PtpUsbBulkContainer header;
                    std::memcpy(std::addressof(header), m_data, sizeof(header));
                    char hex[3 * 24 + 1];
                    HAZE_LOG("  container: length %u type %u code 0x%04x tx %u, in a transfer of %u bytes: %s", header.length,
                             static_cast<u32>(header.type), static_cast<u32>(header.code), header.trans_id, m_received_size,
                             mtplog::Hex(hex, m_data, m_received_size, 24));
                } else if (first) {
                    char hex[3 * 24 + 1];
                    HAZE_LOG("  first transfer of %u bytes is smaller than a container header: %s", m_received_size,
                             mtplog::Hex(hex, m_data, m_received_size, 24));
                }

                if (m_container_length == 0) {
                    return;
                }
                if (m_short_transfer && !m_eot) {
                    HAZE_LOG("  short transfer of %u bytes at %llu of %u: the host split its data, reading on", m_received_size,
                             static_cast<unsigned long long>(m_total_received), m_container_length);
                }
                if (m_eot) {
                    HAZE_LOG("  data phase complete: %llu of %u bytes%s", static_cast<unsigned long long>(m_total_received), m_container_length,
                             m_total_received == m_container_length ? "" : " (MISMATCH: the host sent more than its header said)");
                }
            }
        public:
            constexpr explicit PtpDataParser(void *data, AsyncUsbServer *server, UsbIdleHandler *idle_handler = nullptr) : m_server(server), m_idle_handler(idle_handler), m_received_size(), m_offset(), m_data(static_cast<u8 *>(data)), m_total_received(), m_container_length(), m_short_transfer(), m_eot() { /* ... */ }

            /* The length field of a data phase's container header, header included. Unknown
             * (0xFFFFFFFF, an object of 4 GiB or more) keeps the short transfer as the only end. */
            void SetContainerLength(u32 length) {
                m_container_length = (length >= sizeof(PtpUsbBulkContainer) && length != 0xFFFFFFFFu) ? length : 0;
                this->UpdateEndOfTransmission();
                HAZE_LOG("  data phase: container length %u (%s), %llu bytes received so far%s", length,
                         m_container_length != 0 ? "reading to that length" : "unknown, reading to a short transfer",
                         static_cast<unsigned long long>(m_total_received), m_eot ? ", already complete" : "");
            }

            Result Finalize() {
                /* Read until the transmission completes. */
                while (true) {
                    Result rc = this->Flush();

                    R_SUCCEED_IF(m_eot || haze::ResultEndOfTransmission::Includes(rc));
                    R_TRY(rc);
                }
            }

            Result ReadBuffer(u8 *buffer, u32 count, u32 *out_read_count) {
                *out_read_count = 0;

                while (count > 0) {
                    /* If we cannot read more bytes now, flush. */
                    if (m_offset == m_received_size) {
                        R_TRY(this->Flush());
                    }

                    /* Calculate how many bytes we can read now. */
                    u32 read_size = std::min<u32>(count, m_received_size - m_offset);

                    /* Read this number of bytes. */
                    std::memcpy(buffer + *out_read_count, m_data + m_offset, read_size);
                    *out_read_count += read_size;
                    m_offset += read_size;
                    count -= read_size;
                }

                R_SUCCEED();
            }

            template <typename T>
            Result Read(T *out_t) {
                u32 read_count;
                u8 bytes[sizeof(T)];

                R_TRY(this->ReadBuffer(bytes, sizeof(T), std::addressof(read_count)));

                std::memcpy(out_t, bytes, sizeof(T));

                R_SUCCEED();
            }

            /* NOTE: out_string must contain room for 256 bytes. */
            /* The result will be null-terminated on successful completion. */
            /* Reads a PTP string (UTF-16LE on the wire) into out_string as UTF-8.
             * Worst case is 3 UTF-8 bytes per UTF-16 unit, so a buffer of
             * PtpStringMaxLength * 3 + 1 bytes always fits. */
            Result ReadString(char *out_string, size_t capacity = PtpStringMaxLength * 3 + 1) {
                u8 len;
                R_TRY(this->Read(std::addressof(len)));

                size_t pos = 0;
                bool done = false;
                u32 high = 0;

                /* Appends one code point as UTF-8, dropping it if it would not fit. */
                auto emit = [&](u32 cp) {
                    u8 tmp[4];
                    size_t n;
                    if (cp < 0x80)         { tmp[0] = static_cast<u8>(cp); n = 1; }
                    else if (cp < 0x800)   { tmp[0] = static_cast<u8>(0xC0 | (cp >> 6));  tmp[1] = static_cast<u8>(0x80 | (cp & 0x3F)); n = 2; }
                    else if (cp < 0x10000) { tmp[0] = static_cast<u8>(0xE0 | (cp >> 12)); tmp[1] = static_cast<u8>(0x80 | ((cp >> 6) & 0x3F)); tmp[2] = static_cast<u8>(0x80 | (cp & 0x3F)); n = 3; }
                    else                   { tmp[0] = static_cast<u8>(0xF0 | (cp >> 18)); tmp[1] = static_cast<u8>(0x80 | ((cp >> 12) & 0x3F)); tmp[2] = static_cast<u8>(0x80 | ((cp >> 6) & 0x3F)); tmp[3] = static_cast<u8>(0x80 | (cp & 0x3F)); n = 4; }

                    if (pos + n + 1 > capacity) { return; }
                    for (size_t k = 0; k < n; k++) { out_string[pos++] = static_cast<char>(tmp[k]); }
                };

                /* Read every UTF-16 unit (always consuming the whole string from the wire). */
                for (size_t i = 0; i < len; i++) {
                    u16 chr;
                    R_TRY(this->Read(std::addressof(chr)));

                    if (done) { continue; }

                    if (high != 0) {
                        if (chr >= 0xDC00 && chr <= 0xDFFF) {
                            emit(0x10000 + ((high - 0xD800) << 10) + (chr - 0xDC00));
                            high = 0;
                            continue;
                        }
                        emit(0xFFFD);   /* unpaired high surrogate */
                        high = 0;
                    }

                    if (chr >= 0xD800 && chr <= 0xDBFF) {
                        high = chr;
                    } else if (chr >= 0xDC00 && chr <= 0xDFFF) {
                        emit(0xFFFD);   /* unpaired low surrogate */
                    } else if (chr == 0) {
                        done = true;    /* the string's null terminator */
                    } else {
                        emit(chr);
                    }
                }

                if (high != 0 && !done) { emit(0xFFFD); }

                /* Write null terminator. */
                if (capacity > 0) { out_string[pos] = '\x00'; }

                R_SUCCEED();
            }
    };

}
