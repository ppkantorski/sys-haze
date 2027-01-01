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
#include <haze/settings.hpp>
#include <cstdlib>
#include <strings.h>
#include <sys/stat.h>

namespace haze::settings {

    namespace {

        constinit Settings g_settings = { DefaultUploadBufferMb, true, true };
        constinit bool g_loaded = false;
        constinit u64 g_load_tick = 0;
        constinit bool g_read_config_path = false;   /* ConfigPath (not LegacyPath) has been read */

        constexpr u64 RefreshIntervalNs = 1'000'000'000;

        constexpr const char DefaultConfig[] =
            "; sys-haze settings. Changes take effect right away, also while a host stays connected.\n"
            "\n"
            "[sys-haze]\n"
            "; Memory (MB) borrowed while receiving files, so transfers keep going while the SD card\n"
            "; writes. Returned as soon as each file is done, and never so much that less than 8 MB\n"
            "; stays free. 0, 2, 4, 8 or 16. Sending files uses up to 8.\n"
            "upload_buffer_mb=16\n"
            "\n"
            "; Ultrahand notifications when a host connects or disconnects, and when transfers start\n"
            "; and finish. true or false.\n"
            "notifications=false\n"
            "\n"
            "; Desktop metadata copied along with folders (macOS .DS_Store and ._ files, Windows\n"
            "; Thumbs.db and desktop.ini) is removed again right after it arrives. Other hidden\n"
            "; files are kept. true or false.\n"
            "skip_host_metadata=true\n"
            "\n"
            "; Custom partitions: each section below shows a folder as its own storage.\n"
            "; [Contents]\n"
            "; Path=atmosphere/contents\n";

        bool Exists(const char *path) {
            struct stat st;
            return stat(path, std::addressof(st)) == 0;
        }

        void CreateDefault() {
            mkdir("sdmc:/config", 0777);
            mkdir(ConfigDirectory, 0777);
            if (FILE *f = fopen(ConfigPath, "w"); f != nullptr) {
                fwrite(DefaultConfig, 1, sizeof(DefaultConfig) - 1, f);
                fclose(f);
            }
        }

        char *Trim(char *s) {
            while (*s == ' ' || *s == '\t') {
                ++s;
            }
            size_t len = std::strlen(s);
            while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r' || s[len - 1] == '\n')) {
                s[--len] = '\0';
            }
            return s;
        }

        bool ParseBool(const char *value, bool fallback) {
            if (::strcasecmp(value, "true") == 0 || ::strcasecmp(value, "on") == 0 || std::strcmp(value, "1") == 0) {
                return true;
            }
            if (::strcasecmp(value, "false") == 0 || ::strcasecmp(value, "off") == 0 || std::strcmp(value, "0") == 0) {
                return false;
            }
            return fallback;
        }

        /* 0, or the largest power of two from 2 to MaxUploadBufferMb not above the value. */
        u32 ParseBufferSize(const char *value, u32 fallback) {
            char *end = nullptr;
            const unsigned long mb = std::strtoul(value, std::addressof(end), 10);
            if (end == value) {
                return fallback;
            }
            if (mb < 2) {
                return 0;
            }
            u32 size = 2;
            while (size * 2 <= std::min<unsigned long>(mb, MaxUploadBufferMb)) {
                size *= 2;
            }
            return size;
        }

    }

    void Load() {
        Settings settings = { DefaultUploadBufferMb, true, true };

        /* Created only at the first read. Later, a missing file is most likely the overlay's
         * edit under way (Ultrahand removes config.ini, then renames its new copy into place):
         * the settings read before stay, and the file is not written over. */
        if (!g_loaded && !Exists(ConfigPath) && !Exists(LegacyPath)) {
            CreateDefault();
        }

        /* The older file only until the new one has been read once: otherwise, while the
         * overlay replaces config.ini, the old file's values would come back for a moment. */
        FILE *f = fopen(ConfigPath, "r");
        if (f != nullptr) {
            g_read_config_path = true;
        } else if (!g_read_config_path) {
            f = fopen(LegacyPath, "r");
        }
        if (f == nullptr && g_loaded) {
            g_load_tick = armGetSystemTick();
            return;
        }

        if (f != nullptr) {
            char line[256];
            bool in_section = false;
            while (fgets(line, sizeof(line), f)) {
                char *p = Trim(line);
                if (*p == '\0' || *p == ';' || *p == '#') {
                    continue;
                }

                if (*p == '[') {
                    char *end = std::strchr(p, ']');
                    if (end != nullptr) {
                        *end = '\0';
                        in_section = ::strcasecmp(Trim(p + 1), SectionName) == 0;
                    }
                    continue;
                }

                char *eq = std::strchr(p, '=');
                if (!in_section || eq == nullptr) {
                    continue;
                }
                *eq = '\0';
                const char *key   = Trim(p);
                const char *value = Trim(eq + 1);

                if (::strcasecmp(key, "upload_buffer_mb") == 0) {
                    settings.upload_buffer_mb = ParseBufferSize(value, settings.upload_buffer_mb);
                } else if (::strcasecmp(key, "notifications") == 0) {
                    settings.notifications = ParseBool(value, settings.notifications);
                } else if (::strcasecmp(key, "skip_host_metadata") == 0) {
                    settings.skip_host_metadata = ParseBool(value, settings.skip_host_metadata);
                }
            }
            fclose(f);
        }

        /* Logged only when something changed (Refresh reads it often during a copy). */
        if (!g_loaded || settings.upload_buffer_mb != g_settings.upload_buffer_mb ||
            settings.notifications != g_settings.notifications || settings.skip_host_metadata != g_settings.skip_host_metadata) {
            HAZE_LOG("settings: upload_buffer_mb=%u, notifications=%s, skip_host_metadata=%s", settings.upload_buffer_mb,
                     settings.notifications ? "true" : "false", settings.skip_host_metadata ? "true" : "false");
        }
        g_settings  = settings;
        g_loaded    = true;
        g_load_tick = armGetSystemTick();
    }

    void Refresh() {
        if (g_loaded && armTicksToNs(armGetSystemTick() - g_load_tick) < RefreshIntervalNs) {
            return;
        }
        Load();
    }

    const Settings &Get() {
        return g_settings;
    }

}
