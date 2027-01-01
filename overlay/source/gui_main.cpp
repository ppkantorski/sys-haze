#include "gui_main.hpp"
#include "memory_widget.hpp"
#include "sd_link.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#if defined(__SWITCH2__)
#include <module_funcs.hpp>
#endif

namespace {

    // The module's files (see sys-haze's settings.hpp and mtp_log.hpp)
    constexpr const char* ConfigPath  = "/config/sys-haze/config.ini";
    constexpr const char* ConfigDir   = "/config/sys-haze";
    constexpr const char* Section     = "sys-haze";
    constexpr const char* LogFlagPath = "/config/sys-haze/logging.flag";
    constexpr const char* LogPath     = "/config/sys-haze/log.txt";
    constexpr const char* LinkPath    = "/config/sys-haze/usb.txt";   // written by sys-haze

#if defined(__SWITCH2__)
    constexpr const char* PluginName  = "sys-haze";
#else
    constexpr u64 ProgramId       = 0x0000000000000123ULL;
    constexpr const char* FlagDir = "/atmosphere/contents/0000000000000123/flags";
    constexpr const char* Boot2   = "/atmosphere/contents/0000000000000123/flags/boot2.flag";
#endif
    // The upload buffer's steps, as the module takes them (MaxUploadBufferMb in settings.hpp)
    constexpr u32 BufferSteps[] = { 0, 2, 4, 8, 16 };
    constexpr u32 DefaultBufferMb = 16;

    // The module never borrows so much that less than this stays free (overlapped_file_writer.hpp)
    constexpr u64 ReserveBytes = 8ULL * 1024 * 1024;

    // Text in the user's language, from /config/sys-haze/lang/<lang>.json (the key itself
    // when it has no translation)
    std::string tr(const std::string& key) {
        std::shared_lock<std::shared_mutex> lock(tsl::gfx::s_translationCacheMutex);
        const auto it = ult::translationCache.find(key);
        return it != ult::translationCache.end() ? it->second : key;
    }

    // Largest font size, up to maxSize, at which text fits in maxWidth
    u32 fitFontSize(tsl::gfx::Renderer* renderer, const std::string& text, u32 maxSize, s32 maxWidth) {
        u32 size = maxSize;
        while (size > 10 && static_cast<s32>(renderer->getTextDimensions(text, false, size).first) > maxWidth)
            --size;
        return size;
    }

    // The hint lines, each right under the item it is about (drawn low enough in its row that
    // the cursor's frame around the item above stays clear of the text)
    constexpr const char* HintNotInstalled = "sys-haze is not installed.";

    // A hint line, drawn as ovl-sysmodules draws its section hints: its info glyph, then the
    // text. Every hint uses one size (the largest, up to 15, at which all of them fit), so it
    // only shrinks for a long translation.
    tsl::elm::CustomDrawer* hintLine(const char* text) {
        return new tsl::elm::CustomDrawer([line = "\uE150  " + tr(text)](tsl::gfx::Renderer* renderer, s32 x, s32 y, s32 w, s32 h) {
            static u32 size = 0;
            if (!size) {
                const s32 maxWidth = static_cast<s32>(tsl::cfg::FramebufferWidth) - 30 - (x + 5);
                size = 15;
                for (const char* hint : { HintNotInstalled })
                    size = std::min(size, fitFontSize(renderer, "\uE150  " + tr(hint), 15, maxWidth));
            }
            renderer->drawString(line, false, x + 5, y + 19, size, tsl::warningTextColor);
        });
    }

    bool exists(const char* path) {
        struct stat st;
        return stat(path, &st) == 0;
    }

    // ---- config.ini ------------------------------------------------------------------------

    std::string readValue(const char* key) {
        return ult::parseValueFromIniSection(ConfigPath, Section, key);
    }

    // As the module parses it: true/on/1, false/off/0, else the default
    bool readBool(const char* key, bool fallback) {
        const std::string v = readValue(key);
        if (v.empty())
            return fallback;
        if (!strcasecmp(v.c_str(), "true") || !strcasecmp(v.c_str(), "on") || v == "1")
            return true;
        if (!strcasecmp(v.c_str(), "false") || !strcasecmp(v.c_str(), "off") || v == "0")
            return false;
        return fallback;
    }

    // As the module reads it: 0, or the largest step not above the value
    u32 readBufferMb() {
        const std::string v = readValue("upload_buffer_mb");
        if (v.empty())
            return DefaultBufferMb;
        char* end = nullptr;
        const unsigned long mb = std::strtoul(v.c_str(), &end, 10);
        if (end == v.c_str())
            return DefaultBufferMb;
        u32 best = 0;
        for (const u32 step : BufferSteps)
            if (step <= mb)
                best = step;
        return best;
    }

    void writeValue(const char* key, const std::string& value) {
        mkdir("/config", 0777);
        mkdir(ConfigDir, 0777);
        ult::setIniFileValue(ConfigPath, Section, key, value);
    }

    // ---- the module ------------------------------------------------------------------------

    bool moduleRunning() {
#if defined(__SWITCH2__)
        return ult::module::isActive(PluginName);
#else
        u64 pid = 0;
        return R_SUCCEEDED(pmdmntGetProcessId(&pid, ProgramId)) && pid != 0;
#endif
    }

    bool moduleInstalled() {
#if defined(__SWITCH2__)
        return ult::module::exists(PluginName);
#else
        return exists("/atmosphere/contents/0000000000000123/exefs.nsp");
#endif
    }

    bool autoStarts() {
#if defined(__SWITCH2__)
        return ult::module::autoStarts(PluginName);
#else
        return exists(Boot2);
#endif
    }

    bool setAutoStart(bool on) {
#if defined(__SWITCH2__)
        return ult::module::setAutoStart(PluginName, on);
#else
        if (on) {
            mkdir(FlagDir, 0777);
            if (FILE* f = std::fopen(Boot2, "wb"))
                std::fclose(f);
        } else {
            std::remove(Boot2);
        }
        return exists(Boot2) == on;
#endif
    }

    void notify(const std::string& text) {
        if (tsl::notification)
            tsl::notification->showNow(ult::NOTIFY_HEADER + text, 22);
    }

    // A notification as sys-haze posts its own (notifier.cpp): a .notify file under the same
    // app name, so it has the same title and icon (SysHaze.rgba, which sys-haze writes when it
    // starts) and Ultrahand's per-app silencing covers it. Written under another name and then
    // renamed, so it is never read half written; named by the system tick, as Ultrahand expects.
    void postModuleNotification(const std::string& text) {
        std::string json = "{\"title\":\"sys-haze\",\"text\":\"";
        for (const char c : text) {
            if (c == '"' || c == '\\') {
                json += '\\';
                json += c;
            } else if (static_cast<unsigned char>(c) >= 0x20) {
                json += c;
            }
        }
        json += "\",\"font_size\":22}";

        ult::createDirectory(ult::NOTIFICATIONS_PATH);
        const std::string base = ult::NOTIFICATIONS_PATH + "SysHaze-" + std::to_string(armGetSystemTick());
        const std::string tmp  = base + ".tmp";
        FILE* f = std::fopen(tmp.c_str(), "wb");
        if (!f)
            return;
        const bool ok = std::fwrite(json.data(), 1, json.size(), f) == json.size();
        std::fclose(f);
        if (!ok || std::rename(tmp.c_str(), (base + ".notify").c_str()) != 0)
            std::remove(tmp.c_str());
    }

    // The SD card's file system, "exFAT" or "FAT32", or nullptr when it can't be told.
    //
    // fs reports no file system type for the card, so it is read from file timestamps, which
    // the two store differently:
    //   - FAT32 keeps the modified time in 2-second steps (always an even second) and the
    //     accessed time as a date only (the same time of day for every file);
    //   - exFAT keeps 10 ms steps for the modified time (odd seconds happen) and a time of day
    //     for the accessed time.
    // So an odd modified second, or two files accessed at different times of day, is exFAT;
    // at least four files that all look like FAT32 is FAT32; anything else is not told.
    // Reads the timestamps of up to 16 files in a few folders every card has; once per open.
    const char* sdFormat() {
        FsFileSystem* fs = fsdevGetDeviceFileSystem("sdmc");
        if (!fs)
            return nullptr;

        int samples = 0;
        bool exfat = false;
        bool haveTod = false;
        u64 firstTod = 0;
        char path[FS_MAX_PATH];
        for (const char* dirPath : { "/", "/config/sys-haze/", "/switch/", "/switch/.overlays/", "/atmosphere/", "/bootloader/" }) {
            FsDir dir;
            std::snprintf(path, sizeof(path), "%s", dirPath);
            if (R_FAILED(fsFsOpenDirectory(fs, path, FsDirOpenMode_ReadFiles, &dir)))
                continue;
            FsDirectoryEntry entries[8];
            s64 count = 0;
            if (R_SUCCEEDED(fsDirRead(&dir, &count, 8, entries))) {
                for (s64 i = 0; i < count && samples < 16 && !exfat; ++i) {
                    std::snprintf(path, sizeof(path), "%s%s", dirPath, entries[i].name);
                    FsTimeStampRaw ts{};
                    if (R_FAILED(fsFsGetFileTimeStampRaw(fs, path, &ts)) || !ts.is_valid || ts.modified == 0)
                        continue;
                    ++samples;
                    if (ts.modified & 1)
                        exfat = true;
                    if (ts.accessed != 0) {
                        const u64 tod = ts.accessed % 86400;
                        if (!haveTod) {
                            haveTod = true;
                            firstTod = tod;
                        } else if (tod != firstTod) {
                            exfat = true;
                        }
                    }
                }
            }
            fsDirClose(&dir);
            if (exfat || samples >= 16)
                break;
        }
        if (exfat)
            return "exFAT";
        return samples >= 4 ? "FAT32" : nullptr;
    }

    // The USB link sys-haze reports in usb.txt (async_usb_server.cpp): "USB 3.0" and so on,
    // "Not Connected", or empty when sys-haze isn't running or hasn't written it yet
    std::string linkText(bool running) {
        if (!running)
            return {};
        char status[16] = {};
        if (FILE* f = std::fopen(LinkPath, "r")) {
            const size_t n = std::fread(status, 1, sizeof(status) - 1, f);
            std::fclose(f);
            status[n] = '\0';
        }
        if (!std::strcmp(status, "3.0") || !std::strcmp(status, "2.0") || !std::strcmp(status, "1.1"))
            return std::string("USB ") + status;
        if (!std::strcmp(status, "none"))
            return tr("Not Connected");
        if (!std::strcmp(status, "connected"))
            return tr("Connected");
        return {};
    }

    // "1.4 MB", "512 KB", "37 B"
    std::string formatSize(u64 bytes) {
        char text[24];
        if (bytes >= 1024ULL * 1024)
            std::snprintf(text, sizeof(text), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
        else if (bytes >= 1024)
            std::snprintf(text, sizeof(text), "%llu KB", static_cast<unsigned long long>(bytes / 1024));
        else
            std::snprintf(text, sizeof(text), "%llu B", static_cast<unsigned long long>(bytes));
        return text;
    }

}

GuiMain::GuiMain() {
    m_running = moduleRunning();
}

GuiMain::~GuiMain() {
    // A start or stop still under way finishes first (its thread uses this object)
    reapThread();
}

tsl::elm::Element* GuiMain::createUI() {
    auto* rootFrame = new tsl::elm::HeaderOverlayFrame(97);
    rootFrame->setHeader(new tsl::elm::CustomDrawer([](tsl::gfx::Renderer* renderer, s32 x, s32 y, s32 w, s32 h) {
        renderer->drawString("sys-haze", false, 20, 52, 32, tsl::defaultOverlayColor);
        renderer->drawString(VERSION, false, 20, 75, 15, tsl::bannerVersionTextColor);
        drawMemoryWidget(renderer);
    }));

    auto* list = new tsl::elm::List();

    // ---- Module ------------------------------------------------------------------------
    auto* moduleHeader = new tsl::elm::CategoryHeader(tr("Module"));
    {
        // The SD card, "DDR200 <divider> exFAT", as Status Monitor's Full mode names it; either
        // part alone when the other can't be told
        const char* format = sdFormat();   // (first: it reads the card, so the card's clock is on)
        const char* link   = sd_link::name();
        std::string card = link ? link : "";
        if (link && format)
            card += " " + ult::DIVIDER_SYMBOL + " ";
        if (format)
            card += format;
        moduleHeader->setValue(card);
    }
    list->addItem(moduleHeader);

    m_runningItem = new tsl::elm::ToggleListItem(tr("Enable"), m_running);
    m_runningItem->setStateChangedListener([this](bool on) { this->startStop(on); });
    list->addItem(m_runningItem);
    if (!moduleInstalled())
        list->addItem(hintLine(HintNotInstalled), 30);

    auto* bootItem = new tsl::elm::ToggleListItem(tr("Start at Boot"), autoStarts());
    bootItem->setStateChangedListener([bootItem](bool on) {
        if (!setAutoStart(on)) {
            bootItem->setState(!on);
            notify(tr("Start at Boot could not be changed."));
        }
    });
    list->addItem(bootItem);

    // ---- Transfers ---------------------------------------------------------------------
    // sys-haze reads config.ini again where each setting is used (settings::Refresh), so these
    // apply at once, also while a PC stays connected.
    m_transfersHeader = new tsl::elm::CategoryHeader(tr("Transfers"));
    m_linkShown = linkText(m_running);
    m_transfersHeader->setValue(m_linkShown);   // the USB link, while sys-haze runs
    m_linkCheckTick = armGetSystemTick();
    list->addItem(m_transfersHeader);

    // Upload Buffer: memory borrowed while a file is received.
    // The steps that fit in the memory free now, less what the module always leaves free.
    // The setting stays listed even when it no longer fits (the module then takes what fits).
    const u32 current = readBufferMb();
    const u64 freeBytes = systemFreeBytes();
    const u64 usable = freeBytes > ReserveBytes ? freeBytes - ReserveBytes : 0;
    std::vector<u32> steps;
    std::vector<std::string> names;
    for (const u32 step : BufferSteps) {
        if (step != 0 && static_cast<u64>(step) * 1024 * 1024 > usable && step != current)
            continue;
        steps.push_back(step);
        names.push_back(step == 0 ? ult::OFF : std::to_string(step) + " MB");
    }
    if (steps.size() < 2) {
        // Nothing but Off fits: still offer the smallest, the module takes what it can
        steps.push_back(2);
        names.push_back("2 MB");
    }
    s16 index = 0;
    for (size_t i = 0; i < steps.size(); ++i)
        if (steps[i] == current)
            index = static_cast<s16>(i);

    auto* buffer = new tsl::elm::NamedStepTrackBarV2(tr("Upload Buffer"), "", names, nullptr, nullptr, {}, "", false, false);
    // The callback first: setProgress then sets the value in the bar's own range (without
    // one it uses the old 0-100 range, and the handle is drawn far past the bar's end)
    buffer->setSimpleCallback([steps, last = current](s16 value, s16 idx) mutable {
        (void)value;
        if (idx < 0 || static_cast<size_t>(idx) >= steps.size() || steps[idx] == last)
            return;
        last = steps[idx];
        writeValue("upload_buffer_mb", std::to_string(last));
    });
    buffer->setProgress(static_cast<u8>(index));
    list->addItem(buffer);

    auto* notifyItem = new tsl::elm::ToggleListItem(tr("Notifications"), readBool("notifications", true));
    notifyItem->setStateChangedListener([](bool on) {
        writeValue("notifications", on ? "true" : "false");
        if (on)
            postModuleNotification(tr("Notifications Enabled"));
    });
    list->addItem(notifyItem);

    auto* metaItem = new tsl::elm::ToggleListItem(tr("Exclude Metadata"), readBool("skip_host_metadata", true));
    metaItem->setStateChangedListener([](bool on) { writeValue("skip_host_metadata", on ? "true" : "false"); });
    list->addItem(metaItem);

    // ---- Diagnostics -------------------------------------------------------------------
    list->addItem(new tsl::elm::CategoryHeader(tr("Diagnostics")));

    auto* logItem = new tsl::elm::ToggleListItem(tr("Transfer Log"), exists(LogFlagPath));
    logItem->setStateChangedListener([logItem](bool on) {
        if (on) {
            mkdir("/config", 0777);
            mkdir(ConfigDir, 0777);
            if (FILE* f = std::fopen(LogFlagPath, "wb"))
                std::fclose(f);
        } else {
            std::remove(LogFlagPath);
        }
        if (exists(LogFlagPath) != on) {
            logItem->setState(!on);
            notify(tr("The log could not be changed."));
        }
    });
    list->addItem(logItem);

    m_logItem = new tsl::elm::ListItem(tr("Delete Log"));
    m_logItem->setClickListener([this](u64 keys) {
        if (!(keys & KEY_A))
            return false;
        if (!exists(LogPath)) {
            this->refreshLogSize();
            return true;
        }
        // sys-haze holds log.txt open while it logs: it is closed at the next connection
        // after Transfer Log is turned off
        if (std::remove(LogPath) != 0)
            notify(tr("The log is in use: turn the log off and reconnect first."));
        this->refreshLogSize();
        return true;
    });
    list->addItem(m_logItem);
    this->refreshLogSize();

    rootFrame->setContent(list);
    return rootFrame;
}

void GuiMain::refreshLogSize() {
    struct stat st;
    m_logItem->setValue(stat(LogPath, &st) == 0 ? formatSize(static_cast<u64>(st.st_size)) : tr("None"), true);
}

void GuiMain::refreshLink() {
    const std::string text = linkText(m_running);
    if (text != m_linkShown) {
        m_linkShown = text;
        m_transfersHeader->setValue(text);
    }
}

void GuiMain::update() {
    // The USB link: usb.txt, read once a second (a few bytes; sys-haze writes it only when
    // the link changes)
    const u64 now = armGetSystemTick();
    if (now - m_linkCheckTick >= armGetSystemTickFreq()) {
        m_linkCheckTick = now;
        refreshLink();
    }

    if (m_threadLive && m_threadDone.load(std::memory_order_acquire)) {
        reapThread();
        m_running = m_runningAfter.load(std::memory_order_acquire);
        m_runningItem->setState(m_running);
        refreshLink();
        if (m_running != m_wantRunning)
            notify(m_wantRunning ? tr("sys-haze could not be started.") : tr("sys-haze could not be stopped."));
    }
}

bool GuiMain::handleInput(u64 keysDown, u64 keysHeld, const HidTouchState& touchPos,
                          HidAnalogStickState leftJoyStick, HidAnalogStickState rightJoyStick) {
    return false;
}

// ---- starting and stopping -------------------------------------------------------------

void GuiMain::startStop(bool run) {
    // One at a time: a click while one is under way puts the toggle back
    if (m_threadLive) {
        m_runningItem->setState(m_running);
        return;
    }

    m_wantRunning = run;
    m_threadDone.store(false, std::memory_order_release);
    if (R_SUCCEEDED(pluginThreadCreate(&m_thread, threadEntry, this, nullptr, 0x10000, 0x2C))) {
        if (R_SUCCEEDED(threadStart(&m_thread))) {
            m_threadLive = true;
            return;
        }
        threadClose(&m_thread);
    }
    // No thread: here (the click animation waits, but it still happens)
    threadEntry(this);
    m_running = m_runningAfter.load(std::memory_order_acquire);
    m_runningItem->setState(m_running);
}

void GuiMain::threadEntry(void* arg) {
    GuiMain* self = static_cast<GuiMain*>(arg);
#if defined(__SWITCH2__)
    // HEN: a stop asks the plugin to close (sys-haze ends its session and exits), then ends it
    if (self->m_wantRunning) {
        (void)ult::module::moveIntoFolder(PluginName);
        (void)ult::module::start(PluginName);
    } else {
        (void)ult::module::stop(PluginName);
    }
#else
    if (self->m_wantRunning) {
        const NcmProgramLocation location{ .program_id = ProgramId, .storageID = NcmStorageId_None };
        u64 pid = 0;
        (void)pmshellLaunchProgram(0, &location, &pid);
    } else {
        (void)pmshellTerminateProgram(ProgramId);
        // pm reports it gone a moment after
        for (int i = 0; i < 20 && moduleRunning(); ++i)
            svcSleepThread(10'000'000);
    }
#endif
    self->m_runningAfter.store(moduleRunning(), std::memory_order_release);
    self->m_threadDone.store(true, std::memory_order_release);
}

void GuiMain::reapThread() {
    if (!m_threadLive)
        return;
    threadWaitForExit(&m_thread);
    threadClose(&m_thread);
    m_threadLive = false;
}
