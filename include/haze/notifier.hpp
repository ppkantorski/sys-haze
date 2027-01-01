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

/* Ultrahand notifications (sdmc:/config/ultrahand/notifications), titled "sys-haze" with a USB
 * icon, when notifications are on in config.ini and Ultrahand is installed. The text is in
 * Ultrahand's language. The setting is read again before each notification
 * (settings::Refresh), so the overlay's switch applies while a host stays connected.
 *
 * Connected is shown when a host first opens a session on a connection (not for each USB
 * reset while a host sets up the device), disconnected when that connection ends.
 *
 * Transfers are grouped into a batch: the first file a host sends or reads starts it, and it
 * ends once the host has moved no file data for BetweenFilesQuietNs after a file ended (hosts
 * start the next file of a copy within a fraction of a second), or for QuietPeriodNs in the
 * middle of one (a host that stalls), or when the session or connection ends. While it runs,
 * one silent progress notification is rewritten at most twice a second (Ultrahand shows the
 * new text in place: "update": true): the direction, the speed,
 * and either the current file's share, size and time left (a file of ProgressFileMin or more)
 * or the batch's file count and size so far. The batch ends with one summary. An Ultrahand
 * that can't update in place shows the first text until it expires, and sys-haze then stops
 * writing it (it is written again only while its file is still there).
 *
 * Deletions and renames from the host are grouped the same way, into one silent notification
 * after QuietPeriodNs without another. Desktop metadata (haze/host_metadata.hpp) is left out. */
namespace haze::notify {

    enum class Direction {
        Receive,  /* host to console */
        Send,     /* console to host */
    };

    constexpr u64 QuietPeriodNs       = 4'000'000'000;
    constexpr u64 BetweenFilesQuietNs = 2'000'000'000;
    constexpr u64 ProgressFileMin   = 16ull << 20;

    /* Writes the notification icon (sdmc:/config/ultrahand/assets/notifications/SysHaze.rgba)
     * when Ultrahand is installed and it is not this build's; once per start, at the first
     * call. The overlay's "Notifications Enabled" uses it too. */
    void EnsureIcon();

    /* A disconnect is announced only once the link has stayed down for DisconnectGraceNs: a
     * host that resets the device and sets it up again (macOS does, after some transfers)
     * shows neither Disconnected nor Connected. */
    constexpr u64 DisconnectGraceNs = 2'000'000'000;

    void OnUsbConfigured(UsbDeviceSpeed speed);
    void OnUsbDisconnected();
    void OnSessionOpened();

    /* While a disconnect waits out its grace: the time left (else 0). The USB server waits
     * that long for the link, then calls ConfirmDisconnect. */
    u64 DisconnectPendingNs();
    void ConfirmDisconnect();

    /* A transfer in the given direction is under way: starts a batch when there is none. */
    void OnTransferActivity(Direction direction);

    /* A whole file starts moving: its path (shown by name) and size (UINT64_MAX: unknown).
     * FileProgress then gives the bytes of it moved so far; CountBytes ends it. Cheap: a
     * notification is written at most twice a second. */
    void BeginFile(Direction direction, const char *path, u64 size);

    /* The size the host announced for the next file it sends (SendObjectInfo), used when the
     * data itself doesn't give one. */
    void ExpectFileSize(u64 size);
    void FileProgress(u64 bytes);

    void CountFile(Direction direction);
    void CountBytes(Direction direction, u64 bytes);
    void CountFailure();

    /* The host deleted or renamed an item (paths; is_dir for a folder). */
    void OnDeleted(const char *path, bool is_dir);
    void OnRenamed(const char *from, const char *to);
    /* The host made an object at this path: a deletion of the same path not shown yet was an
     * overwrite, and is not shown. */
    void OnCreated(const char *path);

    /* Ends a batch when the host has been quiet long enough, and updates the progress
     * notification. Called while idle (about once a second, from 2 s after the host's last
     * command). */
    void Poll();

    /* Ends the batch now (session closed or failed), and shows pending deletions and renames. */
    void EndBatch();

}
