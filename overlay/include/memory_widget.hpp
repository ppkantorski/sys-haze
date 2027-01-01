#pragma once
#include <tesla.hpp>

// System memory free, as ovl-sysmodules and Ultrahand show it.
//   Switch 1: the System pool (svcGetSystemInfo: 0 total, 1 used, pool 2).
//   Switch 2: svcGetSystemInfo is not allowed for overlays there. The process's total memory
//   is what it uses plus what is still free in the System limit it shares with the system
//   services, so total less used is the system memory free.
inline u64 systemFreeBytes() {
    u64 total = 0, used = 0;
#if !defined(__SWITCH2__)
    svcGetSystemInfo(&used, 1, INVALID_HANDLE, 2);
    svcGetSystemInfo(&total, 0, INVALID_HANDLE, 2);
#else
    if (R_FAILED(svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0)) ||
        R_FAILED(svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0)))
        return 0;
#endif
    return total > used ? total - used : 0;
}

// The memory widget in the header, as ovl-sysmodules draws it ("System Memory", then the
// amount free, coloured by how much is left). Read once a second.
// Method to draw available RAM only
inline void drawMemoryWidget(tsl::gfx::Renderer* renderer) {
    static char ramString[24];
    static tsl::Color ramColor = {0,0,0,0};
    static s32 ramWidth = 0;     // measured when ramString changes
    static s32 labelWidth = 0;   // measured once
    static u64 lastUpdateTick = 0;
    const u64 ticksPerSecond = armGetSystemTickFreq();
    
    const u64 currentTick = armGetSystemTick();
    
    // Update every second
    if (lastUpdateTick == 0 || currentTick - lastUpdateTick >= ticksPerSecond) {
        const u64 freeRamBytes = systemFreeBytes();
        
        float value;
        const char* unit;
        
        if (freeRamBytes >= 1024ULL * 1024 * 1024) {
            value = static_cast<float>(freeRamBytes) / (1024.0f * 1024.0f * 1024.0f);
            unit = "GB";
        } else {
            value = static_cast<float>(freeRamBytes) / (1024.0f * 1024.0f);
            unit = "MB";
        }
        
        int decimalPlaces;
        if (value >= 1000.0f) {
            decimalPlaces = 0;
        } else if (value >= 100.0f) {
            decimalPlaces = 1;
        } else if (value >= 10.0f) {
            decimalPlaces = 2;
        } else {
            decimalPlaces = 3;
        }
        
        std::snprintf(ramString, sizeof(ramString), "%.*f %s %s", decimalPlaces, value, unit, ult::FREE.c_str());
        
        const float freeRamMB = static_cast<float>(freeRamBytes) / (1024.0f * 1024.0f);
        
        if (freeRamMB >= 9.0f){
            ramColor = tsl::healthyRamTextColor;
        } else if (freeRamMB >= 5.0f) {
            ramColor = tsl::neutralRamTextColor;
        } else {
            ramColor = tsl::badRamTextColor;
        }
        
        ramWidth = renderer->getTextDimensions(ramString, false, 20).first;
        lastUpdateTick = currentTick;
    }
    
    if (ult::useDividerLines)   // Theme Settings > Divider Lines (widget | title divider)
        renderer->drawRect(235, 15, 1, 66, renderer->aWithOpacity(tsl::topSeparatorColor));

    if (!ult::hideWidgetBackdrop) {
        if (!ult::hideWidgetBorder) {
            renderer->drawUniformRoundedRect(
                246, 16,
                (ult::extendedWidgetBackdrop ? tsl::cfg::FramebufferWidth - 255 : tsl::cfg::FramebufferWidth - 215) - 2,
                64, renderer->a(tsl::widgetBackdropColor)
            );
        } else {
            renderer->drawUniformRoundedRect(
                245, 15,
                (ult::extendedWidgetBackdrop ? tsl::cfg::FramebufferWidth - 255 : tsl::cfg::FramebufferWidth - 215),
                66, renderer->a(tsl::widgetBackdropColor)
            );
        }
    }
    if (!ult::hideWidgetBorder) {
        // Mirror drawWidget()'s animated colour-wheel border: identical anchor
        // colours, 10s rotation and reverseFlow=false, gated by the same
        // ult::dynamicWidgetBorder toggle. When that's off, &w2 -> nullptr and
        // the border is the plain widgetBorderColor exactly as before.
        const tsl::Switch2Wheel w2 = tsl::makeSwitch2Wheel(
            tsl::s2WidgetBorderColor1,      // anchor[0] UR -- fixed peak
            tsl::s2WidgetBorderColor2,      // anchor[2] LL -- fixed peak
            tsl::s2WidgetBorderColor3,      // anchor[1] LR -- hero bright
            tsl::s2WidgetBorderColor3Deep,  // anchor[1] LR -- hero deep
            tsl::s2WidgetBorderColor4,      // anchor[3] UL -- hero bright
            tsl::s2WidgetBorderColor4Deep,  // anchor[3] UL -- hero deep
            10.0,
            false
        );
        renderer->drawUniformRoundedRectBorder(
            245, 15,
            (ult::extendedWidgetBackdrop ? tsl::cfg::FramebufferWidth - 255 : tsl::cfg::FramebufferWidth - 215),
            66, 3, renderer->a(tsl::widgetBorderColor),
            ult::dynamicWidgetBorder ? &w2 : nullptr
        );
    }

    const int backdropCenterX = 245 + ((tsl::cfg::FramebufferWidth - 255) >> 1);
    
    // First line: "System" label
    size_t y_offset = 44 + 2 - 1;  // Same as the clock y_offset in the reference code
    const char* systemLabel = ult::SYSTEM_RAM.c_str();
    
    if (!labelWidth)
        labelWidth = renderer->getTextDimensions(systemLabel, false, 20).first;
    if (ult::centerWidgetAlignment) {
        renderer->drawString(systemLabel, false, backdropCenterX - (labelWidth >> 1), y_offset, 20, tsl::headerTextColor);
    } else {
        renderer->drawString(systemLabel, false, tsl::cfg::FramebufferWidth - labelWidth - 25, y_offset, 20, tsl::headerTextColor);
    }
    
    // Second line: RAM info
    y_offset += 22;  // Same spacing as in the reference code
    
    if (ult::centerWidgetAlignment) {
        const int currentX = backdropCenterX - (ramWidth >> 1);
        renderer->drawString(ramString, false, currentX, y_offset, 20, ramColor);
    } else {
        renderer->drawString(ramString, false, tsl::cfg::FramebufferWidth - ramWidth - 25, y_offset, 20, ramColor);
    }
}

