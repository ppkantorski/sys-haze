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
#include <haze/console_main_loop.hpp>

#if defined(__SWITCH2__)
#include <kaihen/plugin.h>
#include "plugin_cores.h"

/* The module name header (the block at the start of the read-only segment, which the linker
 * otherwise writes from the file name), with the version after it: the name stays "sys-haze"
 * ({0, length, name}), then, 4-aligned, {"NXVR", length, version}. ovl-sysmodules on
 * Switch 2 shows that version (a plugin has no toolbox.json there). kaiHEN goes by the
 * plugin's file name and reads neither. */
struct HazeModuleHeader {
    u32  name_zero;
    u32  name_length;
    char name[12];                         /* "sys-haze", NUL (and padding to 4) */
    char version_magic[4];                 /* "NXVR" */
    u32  version_length;
    char version[sizeof(HAZE_VERSION)];
};
static_assert(sizeof("sys-haze") <= 12);
__attribute__((section(".nx-module-name"), used, aligned(4)))
static const HazeModuleHeader g_module_header = {
    0, sizeof("sys-haze") - 1, "sys-haze",
    {'N', 'X', 'V', 'R'}, sizeof(HAZE_VERSION) - 1, HAZE_VERSION,
};
#endif

// Sysmodules should not use applet*.
u32 __nx_applet_type = AppletType_None;

// Sysmodules will normally only want to use one FS session.
u32 __nx_fs_num_sessions = 1;

extern "C" {

#if defined(__SWITCH2__)
    /* Switch 2: a kaiHEN plugin (sdmc:/kaihen/plugins/sys-haze/sys-haze.nso), started by kaiHEN's
     * bootstrap after HEN. It has no services until pluginRuntimeInitializeWithService()
     * (main), so startup is there, not in __appInit. The heap: the smallest the kernel
     * gives (2 MiB), which holds the object heap (256 KiB) and everything else. */
    size_t __nx_heap_size = 0x200000;

    void __appInit(void) {}
    void __appExit(void) {}
#else
    /* 2 MiB: the object heap (256 KiB) plus two 512 KiB slots for the overlapped file writer
     * (overlapped_file_writer.hpp), so USB keeps receiving while the SD card writes. */
    #define INNER_HEAP_SIZE 0x200000

    void __libnx_initheap(void)
    {
        static u8 inner_heap[INNER_HEAP_SIZE];
        extern void* fake_heap_start;
        extern void* fake_heap_end;

        // Configure the newlib heap.
        fake_heap_start = inner_heap;
        fake_heap_end   = inner_heap + sizeof(inner_heap);
    }

    // Service initialization.
    void __appInit(void)
    {
        Result rc;

        // Open a service manager session.
        rc = smInitialize();
        if (R_FAILED(rc))
            diagAbortWithResult(MAKERESULT(Module_Libnx, LibnxError_InitFail_SM));

        // Retrieve the current version of Horizon OS.
        rc = setsysInitialize();
        if (R_SUCCEEDED(rc)) {
            SetSysFirmwareVersion fw;
            rc = setsysGetFirmwareVersion(&fw);
            if (R_SUCCEEDED(rc))
                hosversionSet(MAKEHOSVERSION(fw.major, fw.minor, fw.micro));
            setsysExit();
        }

        // Disable this if you don't want to use the filesystem.
        rc = fsInitialize();
        if (R_FAILED(rc))
            diagAbortWithResult(MAKERESULT(Module_Libnx, LibnxError_InitFail_FS));

        // Disable this if you don't want to use the SD card filesystem.
        fsdevMountSdmc();
    }

    // Service deinitialization.
    void __appExit(void)
    {
        smExit();
        // Close extra services you added to __appInit here.
        fsdevUnmountAll(); // Disable this if you don't want to use the SD card filesystem.
        fsExit(); // Disable this if you don't want to use the filesystem.
    }
#endif
}

#if defined(__SWITCH2__)
namespace {

    /* HEN opens a session through the control session only to list the plugin and to ask
     * it to close (pluginServiceAcceptExit): there are no commands. */
    Result HandleCommand(u32, const void *, size_t, void *, size_t *, void *) {
        return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    }

}

static int pluginMain(void *) {
    pluginLeaveGameCores();

    /* The SM session and FS root from kaiHEN's bootstrap. The bootstrap waits 5 s for ready. */
    Handle ready = INVALID_HANDLE, control = INVALID_HANDLE;
    Result rc = pluginRuntimeInitializeWithService(std::addressof(ready), std::addressof(control));
    if (R_FAILED(rc)) {
        return rc;
    }

    /* Stop and Restart (ovl-sysmodules, Ultrahand): HEN asks the plugin to close, so that
     * the MTP session and usb:ds are closed cleanly (console_main_loop.hpp). */
    PluginService service = {};
    Handle exit_event = INVALID_HANDLE;
    rc = pluginServiceStart(std::addressof(service), control, HandleCommand, nullptr);
    if (R_SUCCEEDED(rc)) rc = pluginServiceAcceptExit(std::addressof(service), std::addressof(exit_event));
    if (R_SUCCEEDED(rc)) rc = fsInitialize();
    if (R_SUCCEEDED(rc)) rc = fsdevMountSdmc();
    if (R_FAILED(rc)) {
        /* Not signalled: HEN doesn't list it */
        fsdevUnmountAll();
        fsExit();
        if (service.started) pluginServiceStop(std::addressof(service));
        pluginRuntimeExit();
        return rc;
    }

    /* The serial number and firmware version: their defaults when set:sys can't give them */
    static_cast<void>(haze::LoadDeviceProperties());

    haze::ConsoleMainLoop::SetExitEvent(exit_event);
    svcSignalEvent(ready);

    /* Run until HEN asks the plugin to close. */
    haze::ConsoleMainLoop::RunApplication();

    fsdevUnmountAll();
    fsExit();
    pluginServiceStop(std::addressof(service));
    pluginRuntimeExit();
    return 0;
}

/* A multi-core plugin starts on an 8 KiB main thread stack (bsdsocket's): the plugin runs on a
 * larger one, on the system's cores. (A direct call where the stack is large enough.) */
int main(int, char **) {
    return pluginRunWithStack(pluginMain, nullptr, KAIHEN_PLUGIN_DEFAULT_STACK_SIZE);
}
#else
int main(int argc, char **argv) {
    /* Load device firmware version and serial number. */
    HAZE_R_ABORT_UNLESS(haze::LoadDeviceProperties());

    /* Run the application. */
    haze::ConsoleMainLoop::RunApplication();

    
    /* Return to the loader. */
    return 0;
}
#endif
