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
#include <cstdio>
#include <sys/stat.h>

namespace haze {

    namespace {

        constinit UsbSession g_usb_session;

        /* Whether the last check found the device configured by a host, so that a change is
         * reported once. */
        enum class LinkState { Unknown, Configured, NotConfigured };
        constinit LinkState g_link_state = LinkState::Unknown;

        const char *DirectionName(bool read) {
            return read ? "receive" : "send";
        }

        const char *SpeedName(UsbDeviceSpeed speed) {
            switch (speed) {
                case UsbDeviceSpeed_Full:  return "full speed (USB 1.1)";
                case UsbDeviceSpeed_High:  return "high speed (USB 2.0)";
                case UsbDeviceSpeed_Super: return "super speed (USB 3.0)";
                default:                   return "unknown speed";
            }
        }

        const char *StateName(UsbState state) {
            switch (state) {
                case UsbState_Detached:   return "detached";
                case UsbState_Attached:   return "attached";
                case UsbState_Powered:    return "powered";
                case UsbState_Default:    return "reset";
                case UsbState_Address:    return "addressed";
                case UsbState_Configured: return "configured";
                case UsbState_Suspended:  return "suspended";
                default:                  return "unknown";
            }
        }

        /* The link as the overlay shows it (Transfers header): sdmc:/config/sys-haze/usb.txt holds
         * "3.0", "2.0", "1.1", or "none" while no host has the device configured. Written only
         * when the link changes, under another name first, so a read never sees half a file. */
        void WriteLinkStatus(const char *status) {
            constexpr const char *Path    = "sdmc:/config/sys-haze/usb.txt";
            constexpr const char *TmpPath = "sdmc:/config/sys-haze/usb.tmp";
            mkdir("sdmc:/config", 0777);
            mkdir("sdmc:/config/sys-haze", 0777);
            FILE *f = fopen(TmpPath, "w");
            if (f == nullptr) {
                return;
            }
            const bool ok = fputs(status, f) >= 0;
            fclose(f);
            remove(Path);
            if (!ok || rename(TmpPath, Path) != 0) {
                remove(TmpPath);
            }
        }

        const char *LinkStatus(UsbDeviceSpeed speed) {
            switch (speed) {
                case UsbDeviceSpeed_Full:  return "1.1";
                case UsbDeviceSpeed_High:  return "2.0";
                case UsbDeviceSpeed_Super: return "3.0";
                default:                   return "connected";
            }
        }

        /* How long a cancelled transfer may take to report back. */
        constexpr s64 CancelWaitNs = 500'000'000;

        /* A host has configured the device: noted once per connection. */
        void OnConfigured() {
            if (g_link_state == LinkState::Configured) {
                return;
            }
            g_link_state = LinkState::Configured;

            UsbDeviceSpeed speed = UsbDeviceSpeed_None;
            const Result rc = usbDsGetSpeed(std::addressof(speed));
            if (R_SUCCEEDED(rc)) {
                HAZE_LOG("usb connected: host configured the device at %s", SpeedName(speed));
            } else {
                speed = UsbDeviceSpeed_None;
                HAZE_LOG("usb connected: host configured the device, speed query failed: %s", mtplog::ResultText(rc.GetValue()).text);
            }
            notify::OnUsbConfigured(speed);
            WriteLinkStatus(LinkStatus(speed));
        }

        /* No host has the device configured (cable out, host reset, or not set up yet). */
        void OnNotConfigured() {
            if (g_link_state == LinkState::NotConfigured) {
                return;
            }
            g_link_state = LinkState::NotConfigured;

            HAZE_LOG("usb disconnected: no host has configured the device (cable out, host reset or not set up yet), waiting");
            mtplog::Flush();
            notify::OnUsbDisconnected();
            WriteLinkStatus("none");
        }


        /* Waits for the link to change. While a disconnect waits out its grace (notifier.hpp),
         * at most until the grace ends: then it is announced, and the wait goes on. */
        Result WaitForLinkChange(EventReactor *reactor) {
            s32 waiter_idx;
            const Waiter waiters[1] = { waiterForEvent(usbDsGetStateChangeEvent()) };
            if (const u64 left = notify::DisconnectPendingNs(); left != 0) {
                const Result rc = reactor->WaitForWithTimeout(std::addressof(waiter_idx), waiters, 1, static_cast<s64>(left));
                if (!svc::ResultTimedOut::Includes(rc)) {
                    R_RETURN(rc);
                }
                notify::ConfirmDisconnect();
            }
            R_RETURN(reactor->WaitForWithTimeout(std::addressof(waiter_idx), waiters, 1, -1));
        }

    }

    Result AsyncUsbServer::Initialize(const UsbCommsInterfaceInfo *interface_info, u16 id_vendor, u16 id_product, EventReactor *reactor) {
        m_reactor = reactor;

        /* Set up a new USB session. */
        R_TRY(g_usb_session.Initialize(interface_info, id_vendor, id_product));

        R_SUCCEED();
    }

    void AsyncUsbServer::Finalize() {
        g_usb_session.Finalize();
    }

    Result AsyncUsbServer::TransferPacketImpl(bool read, void *page, u32 size, u32 *out_size_transferred) const {
        u32 urb_id;
        s32 waiter_idx;

        /* If we're not configured yet, wait to become configured first. */
        if (!g_usb_session.GetConfigured()) {
            OnNotConfigured();
            R_TRY(WaitForLinkChange(m_reactor));
            R_TRY(eventClear(usbDsGetStateChangeEvent()));

            R_THROW(haze::ResultNotConfigured());
        }

        OnConfigured();

        /* Select the appropriate endpoint and begin a transfer. */
        UsbSessionEndpoint ep = read ? UsbSessionEndpoint_Read : UsbSessionEndpoint_Write;
        const Result post_rc = g_usb_session.TransferAsync(ep, page, size, std::addressof(urb_id));
        if (R_FAILED(post_rc)) {
            HAZE_LOG("usb %s of %u bytes could not be started: %s", DirectionName(read), size, mtplog::ResultText(post_rc.GetValue()).text);
            R_THROW(post_rc);
        }

        /* The log goes to the card now and then: a transfer that never ends still leaves the log
         * complete up to half a second before it. (A flush every transfer slowed copies down.) */
        mtplog::FlushPeriodic();

        /* Wait for the transfer, and for the link to change. Suspended (the console asleep, or
         * the host idle) and resumed, the transfer goes on. Otherwise the host is gone or reset
         * the device, and a transfer posted before that may never complete: it is cancelled and
         * the session ends, so the host's next session starts on a clean link. */
        const u64 start = armGetSystemTick();
        while (true) {
            const Result wait_rc = m_reactor->WaitFor(std::addressof(waiter_idx), waiterForEvent(g_usb_session.GetCompletionEvent(ep)),
                                                      waiterForEvent(usbDsGetStateChangeEvent()));
            if (R_FAILED(wait_rc)) {
                HAZE_LOG("usb %s of %u bytes interrupted: %s after %llu ms", DirectionName(read), size, mtplog::ResultText(wait_rc.GetValue()).text,
                         static_cast<unsigned long long>(armTicksToNs(armGetSystemTick() - start) / 1'000'000ull));
                R_THROW(wait_rc);
            }
            if (waiter_idx == 0) {
                break;
            }

            R_TRY(eventClear(usbDsGetStateChangeEvent()));
            const UsbState state = g_usb_session.GetState();
            if (state == UsbState_Configured || state == UsbState_Suspended) {
                HAZE_LOG("usb link %s during a %s of %u bytes: it goes on", StateName(state), DirectionName(read), size);
                continue;
            }

            static_cast<void>(g_usb_session.CancelTransfers(ep));
            const Waiter done_waiter[1] = { waiterForEvent(g_usb_session.GetCompletionEvent(ep)) };
            if (R_SUCCEEDED(m_reactor->WaitForWithTimeout(std::addressof(waiter_idx), done_waiter, 1, CancelWaitNs))) {
                u32 ignored;
                static_cast<void>(g_usb_session.GetTransferResult(ep, urb_id, std::addressof(ignored)));
            }
            HAZE_LOG("usb %s of %u bytes stopped after %llu ms: link %s", DirectionName(read), size,
                     static_cast<unsigned long long>(armTicksToNs(armGetSystemTick() - start) / 1'000'000ull), StateName(state));
            OnNotConfigured();
            R_THROW(haze::ResultNotConfigured());
        }

        /* Return what we transferred. */
        const Result rc = g_usb_session.GetTransferResult(ep, urb_id, out_size_transferred);
        HAZE_LOG("usb %s %u of %u bytes in %llu ms: %s", DirectionName(read), R_SUCCEEDED(rc) ? *out_size_transferred : 0, size,
                 static_cast<unsigned long long>(armTicksToNs(armGetSystemTick() - start) / 1'000'000ull), mtplog::ResultText(rc.GetValue()).text);
        R_RETURN(rc);
    }

    Result AsyncUsbServer::ReadPacketWhileIdle(void *page, u32 size, u32 *out_size_transferred, UsbIdleHandler *idle_handler) const {
        u32 urb_id;
        s32 waiter_idx;

        /* If we're not configured yet, wait to become configured first. */
        if (!g_usb_session.GetConfigured()) {
            OnNotConfigured();
            R_TRY(WaitForLinkChange(m_reactor));
            R_TRY(eventClear(usbDsGetStateChangeEvent()));

            R_THROW(haze::ResultNotConfigured());
        }

        OnConfigured();

        /* Begin the read transfer. */
        const Result post_rc = g_usb_session.TransferAsync(UsbSessionEndpoint_Read, page, size, std::addressof(urb_id));
        if (R_FAILED(post_rc)) {
            HAZE_LOG("usb receive of the next request could not be started: %s", mtplog::ResultText(post_rc.GetValue()).text);
            R_THROW(post_rc);
        }
        const u64 start = armGetSystemTick();

        while (true) {
            /* Wait for the read, for any outstanding event transfer, and for the link to change. */
            Waiter waiters[3] = { waiterForEvent(g_usb_session.GetCompletionEvent(UsbSessionEndpoint_Read)) };
            s32 num_waiters = 1;
            if (idle_handler->IsInterruptTransferPending()) {
                waiters[num_waiters++] = waiterForEvent(g_usb_session.GetCompletionEvent(UsbSessionEndpoint_Interrupt));
            }
            const s32 state_waiter = num_waiters;
            waiters[num_waiters++] = waiterForEvent(usbDsGetStateChangeEvent());

            mtplog::Flush();
            const Result rc = m_reactor->WaitForWithTimeout(std::addressof(waiter_idx), waiters, num_waiters, idle_handler->GetIdleTimeoutNs());
            if (svc::ResultTimedOut::Includes(rc)) {
                /* The host is idle; give the handler a chance to do background work. */
                idle_handler->OnIdleTimeout();
                continue;
            }
            if (R_FAILED(rc)) {
                HAZE_LOG("usb wait for the next request interrupted: %s", mtplog::ResultText(rc.GetValue()).text);
                R_THROW(rc);
            }

            if (waiter_idx == 0) {
                /* The host sent us something. */
                break;
            }

            if (waiter_idx == state_waiter) {
                R_TRY(eventClear(usbDsGetStateChangeEvent()));
                const UsbState state = g_usb_session.GetState();
                if (state == UsbState_Suspended) {
                    HAZE_LOG("usb suspended (console asleep or host idle), waiting for the next request");
                    mtplog::Flush();
                    continue;
                }

                /* Resumed, reset or gone. A host that resets the device as the console wakes
                 * leaves the read posted before it unanswered (it never completed, and only
                 * unplugging the cable ended it), so the read is cancelled and posted again.
                 * Nothing is lost: the host sends nothing to a device without a read posted,
                 * and a request that came in meanwhile is the cancelled read's result. */
                static_cast<void>(g_usb_session.CancelTransfers(UsbSessionEndpoint_Read));
                const Waiter read_waiter[1] = { waiterForEvent(g_usb_session.GetCompletionEvent(UsbSessionEndpoint_Read)) };
                if (R_SUCCEEDED(m_reactor->WaitForWithTimeout(std::addressof(waiter_idx), read_waiter, 1, CancelWaitNs))) {
                    u32 got = 0;
                    if (R_SUCCEEDED(g_usb_session.GetTransferResult(UsbSessionEndpoint_Read, urb_id, std::addressof(got))) && got > 0) {
                        HAZE_LOG("usb receive %u of %u bytes (next request, as the link went %s)", got, size, StateName(state));
                        *out_size_transferred = got;
                        R_SUCCEED();
                    }
                }

                if (state != UsbState_Configured) {
                    if (idle_handler->IsInterruptTransferPending()) {
                        static_cast<void>(g_usb_session.CancelTransfers(UsbSessionEndpoint_Interrupt));
                    }
                    HAZE_LOG("usb link %s while waiting for the next request", StateName(state));
                    OnNotConfigured();
                    R_THROW(haze::ResultNotConfigured());
                }

                HAZE_LOG("usb link resumed or reset by the host: the read for the next request is posted again");
                const Result repost_rc = g_usb_session.TransferAsync(UsbSessionEndpoint_Read, page, size, std::addressof(urb_id));
                if (R_FAILED(repost_rc)) {
                    HAZE_LOG("usb receive of the next request could not be started again: %s", mtplog::ResultText(repost_rc.GetValue()).text);
                    R_THROW(repost_rc);
                }
                continue;
            }

            /* An event transfer completed. */
            idle_handler->OnInterruptTransferComplete();
        }

        /* Return what we transferred. */
        const Result rc = g_usb_session.GetTransferResult(UsbSessionEndpoint_Read, urb_id, out_size_transferred);
        HAZE_LOG("usb receive %u of %u bytes (next request, after %llu ms idle): %s", R_SUCCEEDED(rc) ? *out_size_transferred : 0, size,
                 static_cast<unsigned long long>(armTicksToNs(armGetSystemTick() - start) / 1'000'000ull), mtplog::ResultText(rc.GetValue()).text);
        R_RETURN(rc);
    }

    Result AsyncUsbServer::PostInterruptAsync(void *page, u32 size, u32 *out_urb_id) const {
        R_RETURN(g_usb_session.TransferAsync(UsbSessionEndpoint_Interrupt, page, size, out_urb_id));
    }

    Result AsyncUsbServer::GetInterruptResult(u32 urb_id, u32 *out_size_transferred) const {
        const Result rc = g_usb_session.GetTransferResult(UsbSessionEndpoint_Interrupt, urb_id, out_size_transferred);
        HAZE_LOG("event delivered to the host: %s", mtplog::ResultText(rc.GetValue()).text);
        R_RETURN(rc);
    }

    Event *AsyncUsbServer::GetInterruptCompletionEvent() const {
        return g_usb_session.GetCompletionEvent(UsbSessionEndpoint_Interrupt);
    }

    bool AsyncUsbServer::IsConfigured() const {
        return g_usb_session.GetConfigured();
    }

}
