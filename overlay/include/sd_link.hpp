#pragma once

#include <switch.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>

/* The SD card's link, named as Status Monitor's Full mode names it (its SdBus, Utils.hpp):
 * "SDR104", "DDR200" and so on on Switch 1; "Express", "SDR104" or just "microSD" on Switch 2. */
namespace sd_link {

#if defined(__SWITCH2__)

    /* The card's link as fs knows it, by the way that Switch 2 has in place of GetSdCardSpeedMode (gone
     * there): IDeviceOperator -> OpenStorageDeviceManager -> OpenDevice -> OpenOperator -> OperateOut.
     * The mode is sdmmc's SpeedMode, and 16, new on Switch 2, is Express; "microSD" when it can't be told.
     * fs closes the session of a request it doesn't take, so this one is a copy: the session that the
     * overlay reads the card with is never part of it. */
    inline const char *ask() {
        const Handle root = smGetServiceOverride(smEncodeName("fsp-srv"));
        if (root == INVALID_HANDLE) return "microSD";

        enum { SdCardPort = 2, GetSpeedMode = 1 };
        const u8  port = SdCardPort;
        const u64 attribute = 0;
        const s32 operation = GetSpeedMode;
        u8  mode = 0;
        s64 written = 0;
        Service given{}, fs{}, oldOperator{}, manager{}, device{}, deviceOperator{};
        serviceCreate(&given, root);           /* the loader's: copied, never closed */

        Result rc = serviceClone(&given, &fs);
        if (R_SUCCEEDED(rc)) rc = serviceDispatch(&fs, 400, .out_num_objects = 1, .out_objects = &oldOperator);
        if (R_SUCCEEDED(rc)) rc = serviceDispatchIn(&oldOperator, 800, port, .out_num_objects = 1, .out_objects = &manager);
        if (R_SUCCEEDED(rc)) rc = serviceDispatchIn(&manager, 20, attribute, .out_num_objects = 1, .out_objects = &device);
        if (R_SUCCEEDED(rc)) rc = serviceDispatch(&device, 10, .out_num_objects = 1, .out_objects = &deviceOperator);
        if (R_SUCCEEDED(rc)) rc = serviceDispatchInOut(&deviceOperator, 10, operation, written,
            .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_HipcMapTransferAllowsNonSecure | SfBufferAttr_Out },
            .buffers = { { &mode, sizeof(mode) } });
        serviceClose(&deviceOperator);
        serviceClose(&device);
        serviceClose(&manager);
        serviceClose(&oldOperator);
        serviceClose(&fs);

        if (R_FAILED(rc) || written != sizeof(mode)) return "microSD";
        switch (mode) {
            case 10: return "SDR50";
            case 11: return "SDR104";
            case 12: return "DDR50";
            case 16: return "Express";
            default: return "microSD";
        }
    }

    /* Asked once: the menu is built again on every visit. */
    inline const char *name() {
        static const char *const s_name = ask();
        return s_name;
    }

#else

    /* emummc-overclocking's SDR build is installed: a clock above SDR104's is then an overclocked
     * SDR link, not DDR. Its version string, "emummc-overclocking v1.0.3 SDR204", says so (at most
     * 1 MB of the file is read). */
    inline bool sdrBuild() {
        std::FILE *f = std::fopen("sdmc:/bootloader/sys/emummc.kipm", "rb");
        if (!f) return false;
        constexpr std::string_view Marker = "emummc-overclocking v";
        constexpr size_t Tail = 96, Chunk = 16 * 1024;
        bool sdr = false;
        if (char *buf = static_cast<char *>(std::malloc(Chunk + Tail))) {
            size_t have = 0, total = 0;
            while (total < 1024 * 1024) {
                const size_t got = std::fread(buf + have, 1, Chunk, f);
                if (!got) break;
                total += got;
                have += got;
                const size_t at = std::string_view(buf, have).find(Marker);
                if (at != std::string_view::npos) {
                    const char *const end = buf + have;
                    const char *p = buf + at + Marker.size();
                    while (p < end && *p > ' ' && *p < 0x7F) ++p;   /* the version */
                    if (p + 4 <= end) {
                        sdr = std::memcmp(p, " SDR", 4) == 0;
                        break;
                    }
                }
                if (got < Chunk) break;
                /* The last bytes are kept, for a string split between two reads. */
                const size_t keep = std::min(have, Tail);
                std::memmove(buf, buf + have - keep, keep);
                have = keep;
            }
            std::free(buf);
        }
        std::fclose(f);
        return sdr;
    }

    /* The link's name, or nullptr when it can't be told: the clock controller's registers not
     * mapped (an older nx-ovlloader), or the card's clock off just now. Only the clock controller
     * is read, never the SD controller (its registers hang the bus while its clock is off). */
    inline const char *name() {
        constexpr u32 PllUp = (1u << 30) | (1u << 27);   /* enabled, locked */
        constexpr u32 Sdmmc1 = 1u << 14;

        u64 va = 0, size = 0;
        if (R_FAILED(svcQueryMemoryMapping(&va, &size, 0x60006000, 0x1000)) || !va) return nullptr;
        const auto rd = [va](u32 offset) { return *reinterpret_cast<const volatile u32 *>(va + offset); };
        if (!(rd(0x010) & Sdmmc1) || (rd(0x004) & Sdmmc1)) return nullptr;

        const u32 pllc4 = rd(0x5A4), divm = pllc4 & 0xFF, divn = (pllc4 >> 8) & 0xFF;
        const u32 vco = (pllc4 & PllUp) == PllUp && divm ? 38400u * divn / divm : 0;   /* kHz */
        const u32 source = rd(0x150);
        u32 parent = 0;
        switch (source >> 29) {
            case 0: parent = 408000; break;                         /* PLLP_OUT0 */
            case 3: parent = vco / 5; break;                        /* PLLC4_OUT2 */
            case 6: parent = 38400; break;                          /* CLK_M */
            case 7: parent = (pllc4 >> 19) & 0x1F ? 0 : vco; break; /* PLLC4_OUT0 */
            default: break;
        }
        if (!parent) return nullptr;

        /* Above any SDR104 clock: DDR, which runs the card at half of it. */
        u32 khz = parent * 2 / ((source & 0xFF) + 2);
        const bool ddr = khz > 250000 && !sdrBuild();
        if (ddr) khz /= 2;

        /* emummc-overclocking's builds, by card clock. */
        constexpr struct { u32 khz; bool ddr; const char *name; } Builds[] = {
            { 249600, true,  "DDR250" }, { 199680, true,  "DDR200" }, { 166400, true,  "DDR166" },
            { 499200, false, "SDR250" }, { 408000, false, "SDR204" }, { 332800, false, "SDR166" }, { 285257, false, "SDR142" },
        };
        for (const auto &build : Builds)
            if (build.ddr == ddr && khz + 500 > build.khz && khz < build.khz + 500) return build.name;
        return ddr ? "DDR" : khz > 210000 ? "SDR" : khz >= 150000 ? "SDR104" : khz >= 80000 ? "SDR50"
             : khz >= 40000 ? "High Speed" : "Default";
    }

#endif

}
