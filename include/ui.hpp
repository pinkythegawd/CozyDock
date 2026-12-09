// ============================================================================
//  CozyDock — ui.hpp
//  Citro2D dual-screen renderer + touch/button input for the control deck.
//  Author: MikePinku (pinkythegawd)  |  License: MIT
// ============================================================================
#pragma once

#include <3ds.h>
#include <citro2d.h>

#include <string>

namespace cozy {

class App;

// Bottom-screen navigation.
enum class Tab : int {
    Focus = 0,
    Music = 1,
    Ambience = 2,
    Count = 3,
};

// Simple touch-able rectangle in bottom-screen coordinates (320x240).
struct HitRect {
    float x, y, w, h;
    bool contains(float px, float py) const {
        return px >= x && px < x + w && py >= y && py < y + h;
    }
};

class Ui {
public:
    void init();
    void shutdown();

    // Input pipeline: called each frame with fresh hid state.
    void handleInput(App& app, u32 keyDown, u32 keyHeld);

    // Rendering (called between gfxBeginFrame equivalents inside app loop).
    void renderTop(App& app);
    void renderBottom(App& app);

    // Bottom screen is "off": draw nothing but a black lullaby frame and
    // listen for wake gestures.
    bool bottomScreenOff(const App& app) const { return bottomOff_; }
    void setBottomScreenOff(bool on) { bottomOff_ = on; }

    Tab currentTab() const { return tab_; }

private:
    // Bottom tab content renderers.
    void renderFocusTab(App& app);
    void renderMusicTab(App& app);
    void renderAmbienceTab(App& app);
    // Touch dispatch per tab; returns true if a control consumed the tap.
    bool handleFocusTouch(App& app, float tx, float ty);
    bool handleMusicTouch(App& app, float tx, float ty);
    bool handleAmbienceTouch(App& app, float tx, float ty);
    // Shared bottom-screen helpers.
    void drawHeader(const char* title);
    void drawPillButton(const HitRect& r, const char* label, u32 accent,
                        bool active);
    void drawChip(const HitRect& r, const char* label, bool active);
    void drawSlider(float x, float y, float w, float h, float value01,
                    u32 accent);
    void drawVolumeRow(App& app);
    void drawCreditsFooter();

    // Top-screen helpers.
    void drawTopOverlay(App& app);
    void drawBigClock(App& app);
    void drawDateRow(App& app);
    void drawBattery(App& app);
    void drawPomodoroRing(App& app);
    void drawNowPlayingBar(App& app);
    void drawDspBannerOverlay(App& app);
    void drawDimOverlay(App& app);

    C2D_TextBuf textBuf_ = nullptr;
    Tab tab_ = Tab::Focus;
    bool bottomOff_ = false;

    // Touch drag state for the volume slider.
    bool draggingVolume_ = false;

    // Frame-scoped ticker scroll offset for the now-playing marquee.
    float tickerOffset_ = 0.0f;

    // Blink cadence for transition feel.
    float blinkTimer_ = 0.f;
};

// Shared Lo-Fi palette (u32 ABGR as citro2d expects C2D_Color32).
// NOTE: const (not constexpr) — real C2D_Color32 is inline-but-not-constexpr.
namespace palette {
const u32 Background         = C2D_Color32(0x10, 0x12, 0x1C, 0xFF); // #10121C
const u32 Surface        = C2D_Color32(0x1A, 0x1E, 0x2E, 0xFF); // #1A1E2E
const u32 SurfaceAlt     = C2D_Color32(0x22, 0x27, 0x3D, 0xFF);
const u32 Sakura         = C2D_Color32(0xFF, 0x5C, 0x93, 0xFF); // #FF5C93
const u32 Amber          = C2D_Color32(0xFF, 0xB8, 0x6C, 0xFF); // #FFB86C
const u32 Mint           = C2D_Color32(0x50, 0xFA, 0x7B, 0xFF); // #50FA7B
const u32 TextPrimary    = C2D_Color32(0xF8, 0xF8, 0xF2, 0xFF); // #F8F8F2
const u32 TextSecondary  = C2D_Color32(0x8E, 0x95, 0xB0, 0xFF); // #8E95B0
const u32 Dim            = C2D_Color32(0x00, 0x00, 0x00, 0x8C);
const u32 SurfaceBorder  = C2D_Color32(0x30, 0x36, 0x52, 0xFF);
} // namespace palette

// Font size helpers: citro2d draws text at `scale` pixels; system font
// baseline metric is ~30 units, so px->scale conversion lives here.
inline float c2dScaleForPx(float px) { return px / 30.0f; }

} // namespace cozy
