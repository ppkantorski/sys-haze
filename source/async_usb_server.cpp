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

namespace haze {

    namespace {

        constinit UsbSession g_usb_session;

        constinit bool g_logged_configured = false;

        const char *EndpointName(bool read) {
            return read ? "in " : "out";
        }

        /* Logs the link once each time the host configures the device. */
        void LogConfigured() {
            if (g_logged_configured || !mtplog::IsOpen()) {
                return;
            }
            g_logged_configured = true;

            UsbDeviceSpeed speed = UsbDeviceSpeed_None;
            const Result rc = usbDsGetSpeed(std::addressof(speed));
            HAZE_LOG("usb configured: speed %u (2 full, 3 high, 4 super; result 0x%x)", static_cast<u32>(speed), rc.GetValue());
        }

        void LogNotConfigured() {
            HAZE_LOG("usb not configured (cable out, host reset or not set up yet): waiting");
            mtplog::Flush();
            g_logged_configured = false;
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
            LogNotConfigured();
            R_TRY(m_reactor->WaitFor(std::addressof(waiter_idx), waiterForEvent(usbDsGetStateChangeEvent())));
            R_TRY(eventClear(usbDsGetStateChangeEvent()));

            R_THROW(haze::ResultNotConfigured());
        }

        LogConfigured();

        /* Select the appropriate endpoint and begin a transfer. */
        UsbSessionEndpoint ep = read ? UsbSessionEndpoint_Read : UsbSessionEndpoint_Write;
        const Result post_rc = g_usb_session.TransferAsync(ep, page, size, std::addressof(urb_id));
        if (R_FAILED(post_rc)) {
            HAZE_LOG("usb %s post of %u bytes failed: result 0x%x", EndpointName(!read), size, post_rc.GetValue());
            R_THROW(post_rc);
        }

        /* Everything so far goes to the card before waiting: a transfer that never ends still
         * leaves the log complete up to it. */
        mtplog::Flush();

        /* Try to wait for the event. */
        const u64 start = armGetSystemTick();
        const Result wait_rc = m_reactor->WaitFor(std::addressof(waiter_idx), waiterForEvent(g_usb_session.GetCompletionEvent(ep)));
        if (R_FAILED(wait_rc)) {
            HAZE_LOG("usb %s wait for %u bytes ended: result 0x%x after %llu ms", EndpointName(!read), size, wait_rc.GetValue(),
                     static_cast<unsigned long long>(armTicksToNs(armGetSystemTick() - start) / 1'000'000ull));
            R_THROW(wait_rc);
        }

        /* Return what we transferred. */
        const Result rc = g_usb_session.GetTransferResult(ep, urb_id, out_size_transferred);
        HAZE_LOG("usb %s %u of %u bytes in %llu ms: result 0x%x", EndpointName(!read), R_SUCCEEDED(rc) ? *out_size_transferred : 0, size,
                 static_cast<unsigned long long>(armTicksToNs(armGetSystemTick() - start) / 1'000'000ull), rc.GetValue());
        R_RETURN(rc);
    }

    Result AsyncUsbServer::ReadPacketWhileIdle(void *page, u32 size, u32 *out_size_transferred, UsbIdleHandler *idle_handler) const {
        u32 urb_id;
        s32 waiter_idx;

        /* If we're not configured yet, wait to become configured first. */
        if (!g_usb_session.GetConfigured()) {
            LogNotConfigured();
            R_TRY(m_reactor->WaitFor(std::addressof(waiter_idx), waiterForEvent(usbDsGetStateChangeEvent())));
            R_TRY(eventClear(usbDsGetStateChangeEvent()));

            R_THROW(haze::ResultNotConfigured());
        }

        LogConfigured();

        /* Begin the read transfer. */
        const Result post_rc = g_usb_session.TransferAsync(UsbSessionEndpoint_Read, page, size, std::addressof(urb_id));
        if (R_FAILED(post_rc)) {
            HAZE_LOG("usb out post of %u bytes (next command) failed: result 0x%x", size, post_rc.GetValue());
            R_THROW(post_rc);
        }
        const u64 start = armGetSystemTick();

        while (true) {
            /* Wait for the read, and for any outstanding event transfer. */
            Waiter waiters[2] = { waiterForEvent(g_usb_session.GetCompletionEvent(UsbSessionEndpoint_Read)) };
            s32 num_waiters = 1;
            if (idle_handler->IsInterruptTransferPending()) {
                waiters[num_waiters++] = waiterForEvent(g_usb_session.GetCompletionEvent(UsbSessionEndpoint_Interrupt));
            }

            mtplog::Flush();
            const Result rc = m_reactor->WaitForWithTimeout(std::addressof(waiter_idx), waiters, num_waiters, idle_handler->GetIdleTimeoutNs());
            if (svc::ResultTimedOut::Includes(rc)) {
                /* The host is idle; give the handler a chance to do background work. */
                idle_handler->OnIdleTimeout();
                continue;
            }
            if (R_FAILED(rc)) {
                HAZE_LOG("usb out wait for the next command ended: result 0x%x", rc.GetValue());
                R_THROW(rc);
            }

            if (waiter_idx == 0) {
                /* The host sent us something. */
                break;
            }

            /* An event transfer completed. */
            idle_handler->OnInterruptTransferComplete();
        }

        /* Return what we transferred. */
        const Result rc = g_usb_session.GetTransferResult(UsbSessionEndpoint_Read, urb_id, out_size_transferred);
        HAZE_LOG("usb out %u of %u bytes (next command, waited %llu ms): result 0x%x", R_SUCCEEDED(rc) ? *out_size_transferred : 0, size,
                 static_cast<unsigned long long>(armTicksToNs(armGetSystemTick() - start) / 1'000'000ull), rc.GetValue());
        R_RETURN(rc);
    }

    Result AsyncUsbServer::PostInterruptAsync(void *page, u32 size, u32 *out_urb_id) const {
        R_RETURN(g_usb_session.TransferAsync(UsbSessionEndpoint_Interrupt, page, size, out_urb_id));
    }

    Result AsyncUsbServer::GetInterruptResult(u32 urb_id, u32 *out_size_transferred) const {
        const Result rc = g_usb_session.GetTransferResult(UsbSessionEndpoint_Interrupt, urb_id, out_size_transferred);
        HAZE_LOG("event transfer done: result 0x%x", rc.GetValue());
        R_RETURN(rc);
    }

    Event *AsyncUsbServer::GetInterruptCompletionEvent() const {
        return g_usb_session.GetCompletionEvent(UsbSessionEndpoint_Interrupt);
    }

    bool AsyncUsbServer::IsConfigured() const {
        return g_usb_session.GetConfigured();
    }

}
