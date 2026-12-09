// ============================================================================
//  CozyDock — app.cpp
//  Application orchestrator: services, frame loop, settings sweep.
//  Author: MikePinku (pinkythegawd)  |  License: MIT
// ============================================================================
#include "app.hpp"

#include <3ds.h>
#include <3ds/services/ac.h>
#include <3ds/services/gsplcd.h>
#include <3ds/ndsp/ndsp.h>
#include <citro2d.h>
#include <citro3d.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "logger.hpp"

namespace cozy {

bool App::startup() {
    // The app directory must exist before the first log write on a fresh SD.
    ensureAppDirectories();
    Logger::init(kErrorLogPath);
    Logger::info("CozyDock v1.0.0 starting (by MikePinku / pinkythegawd)");

    settings_.load();

    // ---- graphics -----------------------------------------------------------
    gfxInitDefault();
    C3D_Init(C3D_DEFAULT_CMDBUF_SIZE);
    C2D_Init(C2D_DEFAULT_MAX_OBJECTS);
    C2D_Prepare();
    topScene_ = C2D_CreateScreenTarget(GFX_TOP, GFX_LEFT);
    bottomScene_ = C2D_CreateScreenTarget(GFX_BOTTOM, GFX_LEFT);

    ui_.init();
    scenes_.init(settings_.scene);

    // ---- audio --------------------------------------------------------------
    Result dspResult = ndspInit();
    dspAvailable_ = R_SUCCEEDED(dspResult);
    ndspReady_ = dspAvailable_;
    if (!dspAvailable_) {
        Logger::warn("ndspInit failed (0x%08lX) — running without audio; "
                     "copy dspfirm.cdc to sdmc:/3ds/",
                     static_cast<unsigned long>(dspResult));
    }

    stations_.load();
    music_.rescan();
    pomodoro_.configure(settings_);
    audio_.start(dspAvailable_, settings_, music_, stations_);

    // ---- optional networking (internet radio) --------------------------------
    acInit();
    u32 wifiStatus = 0;
    if (R_SUCCEEDED(ACU_GetWifiStatus(&wifiStatus)) && wifiStatus > 0) {
        // socInit requires a ~0x48000-byte aligned shared-memory block.
        static u32 socBuffer[0x48000 / sizeof(u32)]
            __attribute__((aligned(0x1000)));
        if (R_SUCCEEDED(socInit(socBuffer, sizeof(socBuffer)))) {
            socReady_ = true;
            Logger::info("network stack ready (wifi status 0x%08lX)",
                         static_cast<unsigned long>(wifiStatus));
        } else {
            Logger::warn("socInit failed; internet radio disabled");
        }
    } else {
        Logger::info("no Wi-Fi connection; internet radio disabled");
    }

    // Honor the persisted bottom-screen-off preference.
    if (settings_.bottomScreenOff) {
        ui_.setBottomScreenOff(true);
        setBottomScreenPower(false);
    }

    lastTick_ = svcGetSystemTick();
    Logger::info("startup complete");
    return true;
}

void App::run() {
    while (aptMainLoop()) {
        hidScanInput();
        const u32 keyDown = hidKeysDown();
        const u32 keyHeld = hidKeysHeld();

        // START returns to the Homebrew Launcher.
        if (keyDown & KEY_START) {
            Logger::info("START pressed; exiting CozyDock");
            break;
        }

        // Frame delta in seconds (system ticks run at 268 MHz).
        constexpr u64 kTicksPerSecond = 268123480ULL;
        const u64 nowTick = svcGetSystemTick();
        const float dt = static_cast<float>(
            static_cast<double>(nowTick - lastTick_) /
            static_cast<double>(kTicksPerSecond));
        lastTick_ = nowTick;
        const float dtClamped = std::clamp(dt, 1.0f / 240.0f, 1.0f / 20.0f);

        updateOnce(keyDown, keyHeld, dtClamped);

        // ---- render pass -----------------------------------------------------
        C3D_FrameBegin(C3D_FRAME_SYNCDRAW);

        C2D_SceneBegin(topScene_);
        C2D_TargetClear(static_cast<C3D_RenderTarget*>(topScene_), palette::Background);
        ui_.renderTop(*this);

        C2D_SceneBegin(bottomScene_);
        if (ui_.bottomScreenOff(*this)) {
            C2D_TargetClear(static_cast<C3D_RenderTarget*>(bottomScene_), C2D_Color32(0, 0, 0, 0xFF));
        } else {
            C2D_TargetClear(static_cast<C3D_RenderTarget*>(bottomScene_), palette::Background);
            ui_.renderBottom(*this);
        }

        C3D_FrameEnd(0);
    }
}

void App::updateOnce(u32 keyDown, u32 keyHeld, float dtSeconds) {
    clock_.update();
    scenes_.update(dtSeconds);

    // Auto-dismiss + manual dismissal of the DSP-firmware guidance overlay.
    if (dspBannerFrames_ > 0) {
        if (--dspBannerFrames_ == 0) {
            Logger::info("DSP banner timed out; continuing without audio");
        } else if ((keyDown & ~KEY_TOUCH) != 0) {
            dspBannerFrames_ = 0;
        }
    }

    // Pomodoro ticks once per wall-clock second; derive from the frame clock
    // by comparing the displayed second.
    static int lastSecond = -1;
    if (clock_.seconds() != lastSecond) {
        lastSecond = clock_.seconds();
        pomodoro_.tick();
        const ChimeRequest chime = pomodoro_.takeChimeRequest();
        if (chime.play) audio_.playChime(false);
        if (chime.tick) audio_.playChime(true);
    }

    ui_.handleInput(*this, keyDown, keyHeld);
    handleSettingsSweep();
}

void App::handleSettingsSweep() {
    if (settingsDirty_ && settingsDirtyFrames_ > 0) {
        if (--settingsDirtyFrames_ == 0) {
            settings_.save();
            settingsDirty_ = false;
        }
    }
}

void App::setBottomScreenPower(bool on) {
    if (on == bottomPowered_) return;
    bottomPowered_ = on;
    constexpr u32 kBottomMask = GSPLCD_SCREEN_BOTTOM;
    Result res = on ? GSPLCD_PowerOnBacklight(kBottomMask)
                    : GSPLCD_PowerOffBacklight(kBottomMask);
    if (R_FAILED(res)) {
        Logger::warn("GSPLCD backlight toggle failed: 0x%08lX",
                     static_cast<unsigned long>(res));
    } else {
        Logger::info("bottom screen backlight %s", on ? "on" : "off");
    }
}

void App::shutdown() {
    settings_.save();
    audio_.stop();
    acExit();
    if (socReady_) socExit();
    if (ndspReady_) ndspExit();
    ui_.shutdown();
    C2D_Fini();
    C3D_Fini();
    gfxExit();
    Logger::shutdown();
}

} // namespace cozy
