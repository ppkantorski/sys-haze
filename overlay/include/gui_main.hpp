#pragma once
#include <atomic>
#include <functional>
#include <string>
#include <vector>
#include <tesla.hpp>

// sys-haze's overlay: start or stop the module, Start at Boot, and its config.ini settings.
//
// The module reads config.ini again where a setting is used (a file arriving, a notification;
// at most once a second), so Upload Buffer, Notifications and Exclude Metadata apply at
// once, also while a PC stays connected. logging.flag is read when a PC opens a session.
//
//   Switch 1: an Atmosphere sysmodule, 0000000000000123, started and stopped through pm
//             (pm:shell), running state from pm:dmnt, Start at Boot = its boot2.flag.
//   Switch 2: a kaiHEN plugin, /kaihen/plugins/sys-haze/sys-haze.nso, through HEN
//             (libultrahand's module_funcs; never pm or sm, see module_funcs.hpp).
class GuiMain : public tsl::Gui {
  public:
    GuiMain();
    ~GuiMain();

    tsl::elm::Element* createUI() override;
    void update() override;
    bool handleInput(u64 keysDown, u64 keysHeld, const HidTouchState& touchPos,
                     HidAnalogStickState leftJoyStick, HidAnalogStickState rightJoyStick) override;

  private:
    // Starting and stopping can take seconds (Switch 2: a stop waits for the plugin to close),
    // so it runs on a thread of its own; update() shows the result once it is done.
    Thread m_thread{};
    bool m_threadLive = false;
    std::atomic<bool> m_threadDone{true};
    std::atomic<bool> m_runningAfter{false};   // the state the thread found when it ended
    bool m_wantRunning = false;
    static void threadEntry(void* arg);
    void startStop(bool run);
    void reapThread();

    tsl::elm::ToggleListItem* m_runningItem = nullptr;
    tsl::elm::ListItem* m_logItem = nullptr;
    bool m_running = false;
    void refreshLogSize();

    // Transfers header: the USB link (sys-haze's usb.txt), checked once a second
    tsl::elm::CategoryHeader* m_transfersHeader = nullptr;
    std::string m_linkShown;
    u64 m_linkCheckTick = 0;
    void refreshLink();
};
