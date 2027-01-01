#define TESLA_INIT_IMPL
#include <exception_wrap.hpp>
#include "gui_main.hpp"

class OverlaySysHaze : public tsl::Overlay {
  public:
    // Switch 1: pm:shell starts and stops the module, pm:dmnt tells whether it runs.
    // Switch 2: nothing here; the plugin is reached through HEN (libultrahand's module_funcs),
    // and no service is looked up in sm.
    void initServices() override {
#if !defined(__SWITCH2__)
        pmshellInitialize();
        pmdmntInitialize();
#endif
    }

    void exitServices() override {
#if !defined(__SWITCH2__)
        pmdmntExit();
        pmshellExit();
#endif
    }

    std::unique_ptr<tsl::Gui> loadInitialGui() override {
        return std::make_unique<GuiMain>();
    }
};

int main(int argc, char** argv) {
    return tsl::loop<OverlaySysHaze>(argc, argv);
}
