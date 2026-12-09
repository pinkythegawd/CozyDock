// ============================================================================
//  CozyDock — app.hpp
//  Main application orchestrator: state, 60 FPS loop, lifecycle management.
//  Author: MikePinku (pinkythegawd)  |  License: MIT
// ============================================================================
#pragma once

#include <3ds.h>
#include <citro2d.h>

#include <memory>

#include "audio_engine.hpp"
#include "clock_pomodoro.hpp"
#include "config.hpp"
#include "scenes.hpp"
#include "ui.hpp"

namespace cozy {

// Top-level application. Owns every subsystem and drives the frame loop.
class App {
public:
    // Performs libctru service bootstrap; returns false when the app must
    // exit (e.g. renderer init failed).
    bool startup();
    void run();        // blocking 60 FPS loop until APT wants to exit
    void shutdown();

    // ---- subsystem accessors ------------------------------------------------
    Settings& settings() { return settings_; }
    const Settings& settings() const { return settings_; }
    DeskClock& clockRef() { return clock_; }
    Pomodoro& pomodoro() { return pomodoro_; }
    AudioEngine& audio() { return audio_; }
    Scenes& scenes() { return scenes_; }
    MusicLibrary& music() { return music_; }
    Stations& stations() { return stations_; }
    Ui& ui() { return ui_; }

    // Persisted automatically when values change (debounced, see below).
    void markSettingsDirty() { settingsDirty_ = true; settingsDirtyFrames_ = 180; }

    bool dspAvailable() const { return dspAvailable_; }
    bool showDspBanner() const { return dspBannerFrames_ > 0; }
    void queueDspBanner() { dspBannerFrames_ = 420; }   // ~7 s overlay

    C3D_RenderTarget* topScene() const { return topScene_; }
    C3D_RenderTarget* bottomScene() const { return bottomScene_; }

    // Toggles the physical bottom-screen backlight (gspLcd service).
    void setBottomScreenPower(bool on);

private:
    void updateOnce(u32 keyDown, u32 keyHeld, float dtSeconds);
    void handleSettingsSweep();

    Settings settings_;
    DeskClock clock_;
    Pomodoro pomodoro_;
    AudioEngine audio_;
    Scenes scenes_;
    MusicLibrary music_;
    Stations stations_;
    Ui ui_;

    C3D_RenderTarget* topScene_ = nullptr;
    C3D_RenderTarget* bottomScene_ = nullptr;
    bool dspAvailable_ = false;
    bool ndspReady_ = false;
    int  dspBannerFrames_ = 0;
    bool socReady_ = false;
    bool bottomPowered_ = true;
    int settingsDirtyFrames_ = 0;
    bool settingsDirty_ = false;

    // Frame timing.
    u64 lastTick_ = 0;
};

} // namespace cozy
