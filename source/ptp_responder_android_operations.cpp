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
#include <haze.hpp>
#include <haze/ptp_data_builder.hpp>
#include <haze/ptp_data_parser.hpp>
#include <haze/file_read_ahead.hpp>
#include <haze/overlapped_file_writer.hpp>
#include <haze/ptp_responder_types.hpp>

namespace haze {

    Result PtpResponder::GetPartialObject64(PtpDataParser &dp) {
        PtpDataBuilder db(m_buffers->usb_bulk_write_buffer, std::addressof(m_usb_server));

        /* Get the object ID, offset, and size for the file we want to read. */
        u32 object_id, size;
        u64 offset;
        R_TRY(dp.Read(std::addressof(object_id)));
        R_TRY(dp.Read(std::addressof(offset)));
        R_TRY(dp.Read(std::addressof(size)));
        R_TRY(dp.Finalize());

        /* Check if we know about the object. If we don't, it's an error. */
        auto * const obj = m_object_database.GetObjectById(object_id);
        R_UNLESS(obj != nullptr, haze::ResultInvalidObjectId());

        /* Lock the object as a file. */
        FsFile file;
        R_TRY(m_fs.OpenFile(obj->GetName(), FsOpenMode_Read, std::addressof(file)));

        /* Ensure we maintain a clean state on exit. */
        ON_SCOPE_EXIT { m_fs.CloseFile(std::addressof(file)); };

        /* Get the file's size. */
        s64 file_size = 0;
        R_TRY(m_fs.GetFileSize(std::addressof(file), std::addressof(file_size)));

        HAZE_LOG("  GetPartialObject64 of \"%s\": offset %llu, size %u, file is %lld bytes", obj->GetName(),
                 static_cast<unsigned long long>(offset), size, static_cast<long long>(file_size));

        /* The offset must be inside the file; a range past its end is cut to the end, as
         * Android's MTP server does (a host reads a file in chunks, the last one short). */
        R_UNLESS(offset <= static_cast<u64>(file_size), haze::ResultInvalidArgument());
        size = static_cast<u32>(std::min<u64>(size, static_cast<u64>(file_size) - offset));

        /* A host reading a file in chunks starts at offset 0: that read counts the file. */
        const bool first_chunk = offset == 0;
        notify::OnTransferActivity(notify::Direction::Send);
        ON_RESULT_FAILURE { notify::CountFailure(); };

        /* Send the header and data size. */
        R_TRY(db.AddDataHeader(m_request_header, size));

        /* Send the range: the card reads the next part while USB sends this one. */
        s64 size_remaining = size;
        {
            FileReadAhead reader(std::addressof(file), m_buffers->file_system_data_buffer, static_cast<s64>(offset), size);
            while (true) {
                const u8 *buffer;
                u32 bytes_read;
                R_TRY(reader.Next(std::addressof(buffer), std::addressof(bytes_read)));
                if (bytes_read == 0) {
                    break;
                }

                R_TRY(db.AddBuffer(buffer, bytes_read));
                size_remaining -= bytes_read;
            }
        }

        /* Flush the data response. */
        R_TRY(db.Commit());

        /* Write the success response, with the number of bytes sent (as Android's MTP server
         * answers GetPartialObject64). */
        const u32 bytes_sent = static_cast<u32>(size - size_remaining);
        if (first_chunk) {
            notify::CountFile(notify::Direction::Send);
        }
        notify::CountBytes(notify::Direction::Send, bytes_sent);
        R_RETURN(this->WriteResponse(PtpResponseCode_Ok, bytes_sent));
    }

    Result PtpResponder::SendPartialObject(PtpDataParser &rdp) {
        /* Get the object ID, offset, and size for the file we want to write: Android's order,
         * the same as GetPartialObject64's. The object is the one named here. */
        u32 object_id, size;
        u64 offset;
        R_TRY(rdp.Read(std::addressof(object_id)));
        R_TRY(rdp.Read(std::addressof(offset)));
        R_TRY(rdp.Read(std::addressof(size)));
        R_TRY(rdp.Finalize());

        /* Check if we know about the object. If we don't, it's an error. */
        auto * const obj = m_object_database.GetObjectById(object_id);
        R_UNLESS(obj != nullptr, haze::ResultInvalidObjectId());

        /* Lock the object as a file. */
        FsFile file;
        R_TRY(m_fs.OpenFile(obj->GetName(), FsOpenMode_Write | FsOpenMode_Append, std::addressof(file)));

        /* Ensure we maintain a clean state on exit. */
        ON_SCOPE_EXIT { m_fs.CloseFile(std::addressof(file)); };

        /* Get the file's size. */
        s64 file_size = 0;
        R_TRY(m_fs.GetFileSize(std::addressof(file), std::addressof(file_size)));

        HAZE_LOG("  SendPartialObject to \"%s\": offset %llu, size %u, file is %lld bytes", obj->GetName(),
                 static_cast<unsigned long long>(offset), size, static_cast<long long>(file_size));

        /* Ensure the requested offset and size are within range. */
        R_UNLESS(offset + size > offset, haze::ResultInvalidArgument());
        R_UNLESS(static_cast<u64>(file_size) <= offset, haze::ResultInvalidArgument());

        /* Prepare a data parser for the data we are about to receive. */
        PtpDataParser dp(m_buffers->usb_bulk_read_buffer, std::addressof(m_usb_server));

        /* Ensure we have a data header. */
        PtpUsbBulkContainer data_header;
        R_TRY(dp.Read(std::addressof(data_header)));
        R_UNLESS(data_header.type == PtpUsbBulkContainerType_Data,  haze::ResultUnknownRequestType());
        R_UNLESS(data_header.code == m_request_header.code,         haze::ResultOperationNotSupported());
        R_UNLESS(data_header.trans_id == m_request_header.trans_id, haze::ResultOperationNotSupported());
        dp.SetContainerLength(data_header.length);

        /* Begin writing to the filesystem. */
        s64 size_remaining = size;
        notify::OnTransferActivity(notify::Direction::Receive);
        ON_RESULT_FAILURE {
            HAZE_LOG("  SendPartialObject stopped with %lld of %u bytes left", static_cast<long long>(size_remaining), size);
            notify::CountBytes(notify::Direction::Receive, static_cast<u64>(size - size_remaining));
            notify::CountFailure();
        };
        {
            OverlappedFileWriter writer(std::addressof(file), m_buffers->file_system_data_buffer, static_cast<u64>(size));

            while (true) {
                /* Read as many bytes as we can. */
                u8 *buffer;
                R_TRY(writer.AcquireBuffer(std::addressof(buffer)));

                u32 bytes_received;
                const Result read_res = dp.ReadBuffer(buffer, FsBufferSize, std::addressof(bytes_received));

                /* Write to the file. */
                u32 bytes_to_write = std::min<s64>(size_remaining, bytes_received);
                R_TRY(writer.Submit(offset, bytes_to_write));

                size_remaining -= bytes_to_write;
                offset += bytes_to_write;

                /* If we received fewer bytes than the batch size, or have written enough data, we're done. */
                if (haze::ResultEndOfTransmission::Includes(read_res) || size_remaining == 0) {
                    break;
                }

                R_TRY(read_res);
            }

            R_TRY(writer.Finish());
        }

        HAZE_LOG("  SendPartialObject: container %u bytes, wrote %lld of %u bytes", data_header.length,
                  static_cast<long long>(size - size_remaining), size);

        /* Keep the tracked size in sync so this host-initiated write doesn't raise an event. */
        this->UpdateObjectSize(obj, std::addressof(file));

        /* Write the success response, with the number of bytes written: hosts check it against
         * what they sent (Android's MTP server answers SendPartialObject the same way). */
        const u32 bytes_written = static_cast<u32>(size - size_remaining);
        if (!this->TouchDiscard(object_id)) {
            notify::CountBytes(notify::Direction::Receive, bytes_written);
        }
        R_RETURN(this->WriteResponse(PtpResponseCode_Ok, bytes_written));
    }

    Result PtpResponder::TruncateObject(PtpDataParser &dp) {
        /* Get the object ID and size for the file we want to truncate. */
        u32 object_id;
        u64 size;
        R_TRY(dp.Read(std::addressof(object_id)));
        R_TRY(dp.Read(std::addressof(size)));
        R_TRY(dp.Finalize());

        /* Check if we know about the object. If we don't, it's an error. */
        auto * const obj = m_object_database.GetObjectById(object_id);
        R_UNLESS(obj != nullptr, haze::ResultInvalidObjectId());

        /* Lock the object as a file. */
        FsFile file;
        R_TRY(m_fs.OpenFile(obj->GetName(), FsOpenMode_Write, std::addressof(file)));

        /* Ensure we maintain a clean state on exit. */
        ON_SCOPE_EXIT { m_fs.CloseFile(std::addressof(file)); };

        /* Truncate the file. */
        R_TRY(m_fs.SetFileSize(std::addressof(file), size));
        obj->m_size = size;
        this->TouchDiscard(object_id);

        /* Write the success response. */
        R_RETURN(this->WriteResponse(PtpResponseCode_Ok));
    }

    Result PtpResponder::BeginEditObject(PtpDataParser &dp) {
        /* Get the object ID we are going to begin editing. */
        u32 object_id;
        R_TRY(dp.Read(std::addressof(object_id)));
        R_TRY(dp.Finalize());

        /* Check if we know about the object. If we don't, it's an error. */
        auto * const obj = m_object_database.GetObjectById(object_id);
        R_UNLESS(obj != nullptr, haze::ResultInvalidObjectId());

        /* We don't implement transactions, so write the success response. */
        R_RETURN(this->WriteResponse(PtpResponseCode_Ok));
    }

    Result PtpResponder::EndEditObject(PtpDataParser &dp) {
        /* Get the object ID we are going to finish editing. */
        u32 object_id;
        R_TRY(dp.Read(std::addressof(object_id)));
        R_TRY(dp.Finalize());

        /* Check if we know about the object. If we don't, it's an error. */
        auto * const obj = m_object_database.GetObjectById(object_id);
        R_UNLESS(obj != nullptr, haze::ResultInvalidObjectId());
        this->TouchDiscard(object_id);

        /* We don't implement transactions, so write the success response. */
        R_RETURN(this->WriteResponse(PtpResponseCode_Ok));
    }


}
