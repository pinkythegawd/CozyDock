// ============================================================================
//  CozyDock — main.cpp
//  Entry point: service bootstrap, app lifecycle, DSP-firmware fallback.
//  Author: MikePinku (pinkythegawd)  |  License: MIT
// ============================================================================
#include <3ds.h>

#include <cstdio>
#include <cstring>

#include "app.hpp"
#include "config.hpp"
#include "logger.hpp"

namespace {

// True when sdmc:/3ds/dspfirm.cdc is absent. When ndspInit() subsequently
// fails, App/UI render a friendly in-app banner explaining how to dump the
// DSP firmware; the clock and Pomodoro timer stay fully functional.
bool dspFirmwareLikelyMissing() {
    FILE* probe = std::fopen(cozy::kDspFirmwarePath, "rb");
    if (!probe) return true;
    std::fclose(probe);
    return false;
}

} // namespace

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;

    // romfsInit: harmless when there is no embedded ROMFS; kept for assets
    // prepared by future builds (fonts, prerendered scene art, etc.).
    const Result romfsRes = romfsInit();
    const bool romfsOk = R_SUCCEEDED(romfsRes);

    cozy::App app;
    if (!app.startup()) {
        cozy::Logger::error("startup failed; exiting");
        if (romfsOk) romfsExit();
        return 1;
    }

    // Graceful degradation when the DSP firmware is absent: the app shows a
    // dismissible guidance overlay and keeps clock/Pomodoro alive.
    if (dspFirmwareLikelyMissing() && !app.dspAvailable()) {
        cozy::Logger::warn("dspfirm.cdc missing on SD card; showing guidance banner");
        app.queueDspBanner();
    }

    app.run();
    app.shutdown();

    if (romfsOk) romfsExit();
    return 0;
}
