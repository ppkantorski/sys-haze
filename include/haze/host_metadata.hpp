/*
 * Files that desktop systems write for themselves and copy along with a folder: macOS's
 * .DS_Store (Finder's view settings) and AppleDouble "._name" files (extended attributes kept
 * beside the file on volumes without them), Windows' Thumbs.db and desktop.ini, and a few more.
 * They mean nothing on the console. Matched by the file's own name (not its folder), ignoring
 * case. Other names starting with a dot are ordinary files and are kept.
 */
#pragma once

#include <cstring>
#include <strings.h>

namespace haze {

    inline bool IsHostMetadataName(const char *name) {
        if (name == nullptr) {
            return false;
        }
        if (const char *slash = std::strrchr(name, '/'); slash != nullptr) {
            name = slash + 1;
        }

        /* AppleDouble companion of a file ("._" followed by the file's name) */
        if (name[0] == '.' && name[1] == '_' && name[2] != '\0') {
            return true;
        }

        static constexpr const char *Names[] = {
            ".DS_Store",                            /* macOS Finder view settings */
            ".localized",                           /* macOS localized folder marker */
            ".apdisk",                              /* macOS shared-disk settings */
            ".VolumeIcon.icns",                     /* macOS volume icon */
            ".com.apple.timemachine.donotpresent",  /* macOS Time Machine marker */
            "Icon\r",                               /* macOS custom folder icon */
            "Thumbs.db",                            /* Windows thumbnail cache */
            "ehthumbs.db",                          /* Windows Media Center thumbnail cache */
            "ehthumbs_vista.db",
            "desktop.ini",                          /* Windows folder view settings */
        };
        for (const char *n : Names) {
            if (::strcasecmp(name, n) == 0) {
                return true;
            }
        }
        return false;
    }

}
