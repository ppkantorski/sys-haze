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

/* The [sys-haze] section of sdmc:/config/sys-haze/config.ini. The file is created with its
 * defaults and comments when neither it nor the older sdmc:/config/sysHaze/config.ini exists.
 * Custom partitions live in the same file, one section each (ptp_responder.cpp). */
namespace haze::settings {

    constexpr const char *ConfigDirectory = "sdmc:/config/sys-haze";
    constexpr const char *ConfigPath      = "sdmc:/config/sys-haze/config.ini";
    constexpr const char *LegacyPath      = "sdmc:/config/sysHaze/config.ini";
    constexpr const char *SectionName     = "sys-haze";

    struct Settings {
        /* Memory borrowed while receiving a file, so that USB keeps going while the SD card
         * writes. 0 borrows nothing; otherwise a power of two from 2 MB to MaxUploadBufferMb. */
        u32 upload_buffer_mb;
        /* Ultrahand notifications for connecting, disconnecting and transfers. */
        bool notifications;
        /* Desktop metadata files a host copies along (.DS_Store, ._name, Thumbs.db, ...; see
         * haze/host_metadata.hpp) are removed again shortly after they arrive. */
        bool skip_host_metadata;
    };

    /* Powers of two from 2 MB; a larger value in config.ini counts as the maximum. More gains
     * little: past the buffer the card sets the pace, and other modules need the memory too. The
     * writer never borrows so much that less than 8 MB stays free (overlapped_file_writer.hpp). */
    constexpr u32 DefaultUploadBufferMb = 16;
    constexpr u32 MaxUploadBufferMb     = 16;

    /* Reads config.ini, creating it first when there is none. Called at start and when a
     * host opens a session. */
    void Load();

    /* Reads config.ini again if it was last read a second or more ago, so a change made while
     * a host stays connected (the overlay's toggles) applies at once. Nothing polls: it is
     * called only where a setting is about to be used (a file arriving, a notification), so an
     * idle connection costs nothing, and a copy of many files reads the file once a second. */
    void Refresh();

    const Settings &Get();

}
