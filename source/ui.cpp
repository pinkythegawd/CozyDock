// ============================================================================
//  CozyDock — ui.cpp
//  Citro2D dual-screen renderer + touch/button input for the control deck.
//  Author: MikePinku (pinkythegawd)  |  License: MIT
// ============================================================================
#include "ui.hpp"

#include <3ds.h>
#include <citro3d.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "app.hpp"
#include "audio_engine.hpp"
#include "clock_pomodoro.hpp"
#include "logger.hpp"
#include "scenes.hpp"

namespace cozy {

namespace {

// Bottom screen logical resolution.
constexpr float kBottomW = 320.f;
constexpr float kBottomH = 240.f;

// Shared layout metrics.
constexpr float kTabBarH = 30.f;
constexpr float kMargin  = 10.f;

// Pomodoro presets (focus / short / long, minutes).
constexpr struct { int f, s, l; const char* label; } kPresets[] = {
    { 25, 5, 15, "25/5" },
    { 50, 10, 20, "50/10" },
    { 15, 3, 10, "15/3" },
};

constexpr const char* kMonthNames[12] = {
    "Jan", "Feb", "Mar", "Apr", "May", "Jun",
    "Jul", "Aug", "Sep", "Oct", "Nov", "Dec",
};

float clamp01(float v) { return std::clamp(v, 0.0f, 1.0f); }

// citro2d has no dedicated circle primitive; circles are ellipses with
// w == h, positioned from their top-left corner.
void drawCircleSolid(float cx, float cy, float z, float radius, u32 color) {
    C2D_DrawEllipseSolid(cx - radius, cy - radius, z, radius * 2.f,
                         radius * 2.f, color);
}

void measureText(const C2D_Text& text, float scaleX, float scaleY,
                 float* width) {
    C2D_TextGetDimensions(&text, scaleX, scaleY, width, nullptr);
}

void drawTextAt(C2D_TextBuf buf, const char* str, float x, float baselineY,
                float z, float px, u32 color) {
    C2D_TextBufClear(buf);
    C2D_Text text;
    C2D_TextParse(&text, buf, str);
    const float scale = c2dScaleForPx(px);
    float width = 0.f;
    measureText(text, scale, scale, &width);
    (void)width;
    C2D_DrawText(&text, C2D_AtBaseline | C2D_WithColor,
                 x, baselineY, z, scale, scale, color);
}

std::string formatRemaining(int seconds) {
    const int m = seconds / 60;
    const int s = seconds % 60;
    char buf[8];
    std::snprintf(buf, sizeof(buf), "%02d:%02d", m, s);
    return buf;
}

} // namespace

// ---------------------------------------------------------------------------
// Lifecycle
// ---------------------------------------------------------------------------
void Ui::init() {
    textBuf_ = C2D_TextBufNew(2048);
    if (!textBuf_) {
        Logger::error("C2D_TextBufNew failed; text will not render");
    }
    tickerOffset_ = 0.f;
    blinkTimer_ = 0.f;
    bottomOff_ = false;
}

void Ui::shutdown() {
    if (textBuf_) {
        C2D_TextBufDelete(textBuf_);
        textBuf_ = nullptr;
    }
}

// ---------------------------------------------------------------------------
// Input
// ---------------------------------------------------------------------------
void Ui::handleInput(App& app, u32 keyDown, u32 keyHeld) {
    blinkTimer_ += 1.0f / 60.0f;

    touchPosition touch;
    hidTouchRead(&touch);
    const bool touchDown = (keyHeld & KEY_TOUCH) != 0;
    const bool touchTapped = (keyDown & KEY_TOUCH) != 0;

    // Wake gesture for the darkened bottom screen.
    if (bottomOff_) {
        if (keyDown != 0 || touchDown) {
            bottomOff_ = false;
            app.setBottomScreenPower(true);
            app.settings().bottomScreenOff = false;
            app.markSettingsDirty();
        }
        return;
    }

    // ---- keyboard shortcuts -------------------------------------------------
    if (keyDown & KEY_A) app.pomodoro().pauseToggle();
    if (keyDown & KEY_B) app.pomodoro().reset();
    if (keyDown & KEY_Y) app.pomodoro().skipPhase();
    if (keyDown & KEY_X) {
        const AudioTransport t = app.audio().copy().transport;
        if (t == AudioTransport::Playing || t == AudioTransport::Paused) {
            app.audio().sendCommand(AudioCommand::PauseToggle);
        } else {
            app.audio().sendCommand(AudioCommand::PlayLocalIndex, 0);
        }
    }
    if (keyDown & KEY_R) {
        tab_ = static_cast<Tab>((static_cast<int>(tab_) + 1) %
                                static_cast<int>(Tab::Count));
    }
    if (keyDown & KEY_L) {
        tab_ = static_cast<Tab>((static_cast<int>(tab_) +
                                 static_cast<int>(Tab::Count) - 1) %
                                static_cast<int>(Tab::Count));
    }
    if (keyDown & KEY_UP) {
        const int v = std::min(100, app.audio().copy().volumePercent + 10);
        app.audio().setVolumePercent(v);
        app.settings().volume = v;
        app.markSettingsDirty();
    }
    if (keyDown & KEY_DOWN) {
        const int v = std::max(0, app.audio().copy().volumePercent - 10);
        app.audio().setVolumePercent(v);
        app.settings().volume = v;
        app.markSettingsDirty();
    }

    // ---- tab bar touch ------------------------------------------------------
    if (touchTapped && touch.py < kTabBarH) {
        const float tabW = kBottomW / 3.f;
        const int idx = static_cast<int>(touch.px / tabW);
        if (idx >= 0 && idx < static_cast<int>(Tab::Count)) {
            tab_ = static_cast<Tab>(idx);
        }
        return;
    }

    // ---- per-tab content ----------------------------------------------------
    if (touchTapped || (draggingVolume_ && touchDown)) {
        const float tx = static_cast<float>(touch.px);
        const float ty = static_cast<float>(touch.py);
        switch (tab_) {
            case Tab::Focus:    handleFocusTouch(app, tx, ty); break;
            case Tab::Music:    handleMusicTouch(app, tx, ty); break;
            case Tab::Ambience: handleAmbienceTouch(app, tx, ty); break;
            default: break;
        }
        if (!touchDown) draggingVolume_ = false;
    }
}

bool Ui::handleFocusTouch(App& app, float tx, float ty) {
    const HitRect playRect { kMargin, 52.f, 145.f, 52.f };
    const HitRect resetRect { kBottomW - kMargin - 145.f, 52.f, 145.f, 52.f };
    const HitRect skipRect  { kMargin + 50.f, 116.f, 210.f, 38.f };
    const HitRect presetRow { kMargin, 168.f, 300.f, 30.f };

    if (playRect.contains(tx, ty)) {
        Pomodoro& pomo = app.pomodoro();
        if (pomo.phase() == PomodoroPhase::Idle) pomo.start();
        else pomo.pauseToggle();
        return true;
    }
    if (resetRect.contains(tx, ty)) {
        app.pomodoro().reset();
        return true;
    }
    if (skipRect.contains(tx, ty)) {
        app.pomodoro().skipPhase();
        return true;
    }
    if (presetRow.contains(tx, ty)) {
        const float chipW = 300.f / 3.f;
        const int chip = static_cast<int>((tx - presetRow.x) / chipW);
        if (chip >= 0 && chip < 3) {
            Settings& s = app.settings();
            s.focusMinutes = kPresets[chip].f;
            s.shortBreakMinutes = kPresets[chip].s;
            s.longBreakMinutes = kPresets[chip].l;
            app.pomodoro().applyPresets(s.focusMinutes, s.shortBreakMinutes,
                                        s.longBreakMinutes);
            app.markSettingsDirty();
            return true;
        }
    }
    return false;
}

bool Ui::handleMusicTouch(App& app, float tx, float ty) {
    const AudioSnapshot snap = app.audio().copy();

    const HitRect sourceLocal { kMargin, 36.f, 145.f, 28.f };
    const HitRect sourceRadio { kBottomW - kMargin - 145.f, 36.f, 145.f, 28.f };

    if (sourceLocal.contains(tx, ty)) {
        if (snap.playlistCount > 0) {
            app.audio().sendCommand(AudioCommand::PlayLocalIndex, 0);
        }
        return true;
    }
    if (sourceRadio.contains(tx, ty)) {
        if (snap.stationCount > 0) {
            app.audio().sendCommand(AudioCommand::PlayRadioIndex, 0);
        }
        return true;
    }

    // Transport row.
    const float rowY = 76.f;
    const HitRect prevBtn { kMargin, rowY, 60.f, 44.f };
    const HitRect playBtn { kMargin + 70.f, rowY - 6.f, 84.f, 56.f };
    const HitRect nextBtn { kMargin + 164.f, rowY, 60.f, 44.f };
    const HitRect shuffleBtn { kBottomW - kMargin - 40.f, rowY, 40.f, 44.f };

    if (prevBtn.contains(tx, ty)) {
        app.audio().sendCommand(AudioCommand::Prev);
        return true;
    }
    if (playBtn.contains(tx, ty)) {
        if (snap.transport == AudioTransport::Playing ||
            snap.transport == AudioTransport::Paused) {
            app.audio().sendCommand(AudioCommand::PauseToggle);
        } else if (snap.source == AudioSource::RadioStream) {
            app.audio().sendCommand(AudioCommand::PlayRadioIndex,
                                    std::max(0, snap.currentTrackIndex));
        } else {
            app.audio().sendCommand(AudioCommand::PlayLocalIndex,
                                    std::max(0, snap.currentTrackIndex));
        }
        return true;
    }
    if (nextBtn.contains(tx, ty)) {
        app.audio().sendCommand(AudioCommand::Next);
        return true;
    }
    if (shuffleBtn.contains(tx, ty)) {
        const bool on = !app.settings().shuffle;
        app.audio().setShuffle(on);
        app.settings().shuffle = on;
        app.markSettingsDirty();
        return true;
    }

    // Playlist preview rows: top row = item 0/2, bottom row = item 1/3.
    const HitRect playlistRow { 0.f, 132.f, kBottomW, 26.f };
    if (playlistRow.contains(tx, ty)) {
        const int column = tx < kBottomW / 2.f ? 0 : 1;
        const int offset = ty >= 158.f ? 2 : 0;
        const int idx = column + offset;
        if (snap.source == AudioSource::RadioStream && snap.stationCount > 0) {
            app.audio().sendCommand(AudioCommand::PlayRadioIndex,
                                    std::min(idx, snap.stationCount - 1));
        } else if (snap.playlistCount > 0) {
            app.audio().sendCommand(AudioCommand::PlayLocalIndex,
                                    std::min(idx, snap.playlistCount - 1));
        }
        return true;
    }

    // Volume slider.
    const HitRect volumeRow { kMargin, 196.f, 240.f, 22.f };
    if (volumeRow.contains(tx, ty) || draggingVolume_) {
        draggingVolume_ = true;
        const float frac = clamp01((tx - volumeRow.x) / volumeRow.w);
        const int percent = static_cast<int>(frac * 100.f + 0.5f);
        app.audio().setVolumePercent(percent);
        app.settings().volume = percent;
        app.markSettingsDirty();
        return true;
    }
    return false;
}

bool Ui::handleAmbienceTouch(App& app, float tx, float ty) {
    // Scene chips.
    const float chipW = 96.f;
    for (int i = 0; i < static_cast<int>(SceneId::Count); ++i) {
        const HitRect chipRect { kMargin + i * (chipW + 6.f), 44.f, chipW, 34.f };
        if (chipRect.contains(tx, ty)) {
            app.scenes().switchScene(static_cast<SceneId>(i));
            app.settings().scene = static_cast<SceneId>(i);
            app.markSettingsDirty();
            return true;
        }
    }

    // Clock format toggle.
    const HitRect clockToggle { kMargin, 92.f, 145.f, 34.f };
    if (clockToggle.contains(tx, ty)) {
        app.settings().hour24 = !app.settings().hour24;
        app.markSettingsDirty();
        return true;
    }

    // Night dim toggle.
    const HitRect dimToggle { kBottomW - kMargin - 145.f, 92.f, 145.f, 34.f };
    if (dimToggle.contains(tx, ty)) {
        app.settings().nightDim = !app.settings().nightDim;
        app.markSettingsDirty();
        return true;
    }

    // Bottom screen power off.
    const HitRect powerOff { kMargin, 138.f, 300.f, 36.f };
    if (powerOff.contains(tx, ty)) {
        bottomOff_ = true;
        app.settings().bottomScreenOff = true;
        app.setBottomScreenPower(false);
        app.markSettingsDirty();
        return true;
    }

    // Clear today's pomodoro counter.
    const HitRect statsRow { kMargin, 186.f, 300.f, 24.f };
    if (statsRow.contains(tx, ty)) {
        app.pomodoro().resetDailyStats();
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// Top screen
// ---------------------------------------------------------------------------
void Ui::renderTop(App& app) {
    app.scenes().draw();
    drawTopOverlay(app);
}

void Ui::drawTopOverlay(App& app) {
    drawBigClock(app);
    drawDateRow(app);
    drawBattery(app);
    drawPomodoroRing(app);
    drawNowPlayingBar(app);
    if (app.showDspBanner()) {
        drawDspBannerOverlay(app);
    }
    drawDimOverlay(app);
}

void Ui::drawDspBannerOverlay(App& app) {
    // Gentle pulsing card with DSP setup help; never fatal.
    const bool pulse = (static_cast<int>(blinkTimer_ * 2.0f) % 2) == 0;
    C2D_DrawRectSolid(20.f, 44.f, 0.8f, 360.f, 118.f,
                      C2D_Color32(0x1A, 0x1E, 0x2E, 0xEE));
    C2D_DrawRectSolid(20.f, 44.f, 0.85f, 360.f, 2.f,
                      pulse ? palette::Amber : palette::Sakura);

    drawTextAt(textBuf_, "no DSP firmware", 34.f, 66.f, 0.9f, 16.f,
               palette::Amber);
    drawTextAt(textBuf_, "Clock & Pomodoro still run.", 34.f, 86.f, 0.9f, 12.f,
               palette::TextPrimary);
    drawTextAt(textBuf_, "Dump DSP firmware with 'DSP1',", 34.f, 104.f, 0.9f,
               12.f, palette::TextSecondary);
    drawTextAt(textBuf_, "then copy dspfirm.cdc to /3ds/", 34.f, 120.f, 0.9f,
               12.f, palette::TextSecondary);
    drawTextAt(textBuf_, "And relaunch CozyDock for music!", 34.f, 138.f, 0.9f,
               12.f, palette::TextSecondary);
    drawTextAt(textBuf_, "Press any button to dismiss", 34.f, 156.f, 0.9f, 10.f,
               palette::Sakura);
    (void)app;
}

void Ui::drawBigClock(App& app) {
    const DeskClock& dc = app.clockRef();
    char buf[12];
    if (app.settings().hour24) {
        std::snprintf(buf, sizeof(buf), "%02d:%02d", dc.hours24(), dc.minutes());
    } else {
        std::snprintf(buf, sizeof(buf), "%d:%02d", dc.hours12(), dc.minutes());
    }

    C2D_TextBufClear(textBuf_);
    C2D_Text text;
    C2D_TextParse(&text, textBuf_, buf);
    const float size = 46.f;
    const float scale = c2dScaleForPx(size);
    float width = 0.f;
    measureText(text, scale, scale, &width);
    const float x = (kTopWidth - width) / 2.f;
    C2D_DrawText(&text, C2D_AtBaseline | C2D_WithColor,
                 x, 86.f, 0.5f, scale, scale, palette::TextPrimary);

    if (!app.settings().hour24) {
        drawTextAt(textBuf_, dc.isPm() ? "PM" : "AM", x + width + 10.f, 86.f,
                   0.5f, 14.f, palette::Sakura);
    }

    // Pulsing seconds dot.
    if (dc.seconds() % 2 == 0) {
        drawCircleSolid(x + width + (app.settings().hour24 ? 10.f : 36.f),
                        78.f, 0.4f, 3.f, palette::Amber);
    }
}

void Ui::drawDateRow(App& app) {
    const DeskClock& dc = app.clockRef();
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%s · %02d %s %d",
                  dc.weekdayName(), dc.day(),
                  kMonthNames[std::clamp(dc.month(), 1, 12) - 1],
                  dc.year());
    C2D_TextBufClear(textBuf_);
    C2D_Text text;
    C2D_TextParse(&text, textBuf_, buf);
    const float scale = c2dScaleForPx(13.f);
    float width = 0.f;
    measureText(text, scale, scale, &width);
    C2D_DrawText(&text, C2D_AtBaseline | C2D_WithColor,
                 (kTopWidth - width) / 2.f, 106.f, 0.5f, scale, scale,
                 palette::TextSecondary);
}

void Ui::drawBattery(App& app) {
    const DeskClock& dc = app.clockRef();

    char buf[16];
    std::snprintf(buf, sizeof(buf), "%d%%", dc.batteryPercent());
    C2D_TextBufClear(textBuf_);
    C2D_Text text;
    C2D_TextParse(&text, textBuf_, buf);
    const float scale = c2dScaleForPx(12.f);
    float width = 0.f;
    measureText(text, scale, scale, &width);
    const float labelX = kTopWidth - 34.f - width;
    C2D_DrawText(&text, C2D_AtBaseline | C2D_WithColor,
                 labelX, 20.f, 0.5f, scale, scale, palette::TextSecondary);

    const float shellX = kTopWidth - 30.f;
    C2D_DrawRectSolid(shellX, 8.f, 0.5f, 18.f, 10.f, palette::SurfaceBorder);
    C2D_DrawRectSolid(shellX + 18.f, 11.f, 0.5f, 3.f, 4.f,
                      palette::SurfaceBorder);

    const float fill = clamp01(dc.batteryPercent() / 100.f);
    const u32 fillColor = dc.charging() ? palette::Mint
                          : fill < 0.2f ? C2D_Color32(0xFF, 0x80, 0x80, 0xFF)
                                        : palette::Amber;
    C2D_DrawRectSolid(shellX + 2.f, 10.f, 0.6f, 15.f * fill, 6.f, fillColor);

    if (dc.charging()) {
        C2D_DrawTriangle(shellX + 7.f, 9.f, shellX + 12.f, 9.f, shellX + 9.f,
                         19.f, 0.7f, palette::Mint, palette::Mint,
                         palette::Mint);
    }
}

void Ui::drawPomodoroRing(App& app) {
    const Pomodoro& pomo = app.pomodoro();
    if (pomo.phase() == PomodoroPhase::Idle) {
        drawTextAt(textBuf_, "POMODORO READY", (kTopWidth - 0.f) / 2.f - 44.f,
                   132.f, 0.5f, 11.f, palette::TextSecondary);
        return;
    }

    const u32 accent = pomo.phase() == PomodoroPhase::Focus ? palette::Amber
                                                            : palette::Mint;

    const char* label = pomodoroPhaseLabel(pomo.phase());
    C2D_TextBufClear(textBuf_);
    C2D_Text modeText;
    C2D_TextParse(&modeText, textBuf_, label);
    const float modeScale = c2dScaleForPx(12.f);
    float modeW = 0.f;
    measureText(modeText, modeScale, modeScale, &modeW);
    C2D_DrawText(&modeText,
                 C2D_AtBaseline | C2D_WithColor,
                 (kTopWidth - modeW) / 2.f, 134.f, 0.5f, modeScale, modeScale,
                 accent);

    const std::string timeStr = formatRemaining(pomo.remainingSeconds());
    C2D_TextBufClear(textBuf_);
    C2D_Text timeText;
    C2D_TextParse(&timeText, textBuf_, timeStr.c_str());
    const float timeScale = c2dScaleForPx(22.f);
    float timeW = 0.f;
    measureText(timeText, timeScale, timeScale, &timeW);
    C2D_DrawText(&timeText,
                 C2D_AtBaseline | C2D_WithColor,
                 (kTopWidth - timeW) / 2.f, 158.f, 0.5f, timeScale, timeScale,
                 palette::TextPrimary);

    const float barW = 240.f;
    const float barX = (kTopWidth - barW) / 2.f;
    C2D_DrawRectSolid(barX, 166.f, 0.5f, barW, 5.f, palette::Surface);
    C2D_DrawRectSolid(barX, 166.f, 0.6f, barW * clamp01(pomo.progress()), 5.f,
                      accent);
}

void Ui::drawNowPlayingBar(App& app) {
    const AudioSnapshot snap = app.audio().copy();
    if (!app.dspAvailable()) {
        drawTextAt(textBuf_, "NO DSP — clock & pomodoro still run", kMargin,
                   static_cast<float>(kTopHeight) - 14.f, 0.5f, 11.f,
                   palette::Amber);
        return;
    }

    C2D_DrawRectSolid(0.f, static_cast<float>(kTopHeight - 26), 0.4f,
                      static_cast<float>(kTopWidth), 26.f,
                      C2D_Color32(0x0A, 0x0C, 0x18, 0xD8));

    const std::string title =
        snap.nowPlaying.empty() ? std::string("— silence —") : snap.nowPlaying;
    C2D_TextBufClear(textBuf_);
    C2D_Text text;
    C2D_TextParse(&text, textBuf_, title.c_str());
    const float scale = c2dScaleForPx(12.f);
    float textW = 0.f;
    measureText(text, scale, scale, &textW);

    const float maxX = 290.f;   // leave room for the spectrum bars
    if (textW > maxX) {
        tickerOffset_ -= 0.55f;
        if (tickerOffset_ < -(textW + 60.f)) tickerOffset_ = 0.f;
    } else {
        tickerOffset_ = 0.f;
    }
    const float tickerX = 10.f + tickerOffset_;
    C2D_DrawText(&text, C2D_AtBaseline | C2D_WithColor,
                 tickerX, static_cast<float>(kTopHeight) - 8.f, 0.5f, scale,
                 scale, palette::TextPrimary);

    // 16-bar spectrum.
    const float barAreaW = 80.f;
    const float barW = barAreaW / 16.f - 1.f;
    const float baseY = static_cast<float>(kTopHeight) - 4.f;
    const float maxH = 16.f;
    for (int i = 0; i < 16; ++i) {
        const float h = 2.f + snap.spectrum[i] * maxH;
        const float x = static_cast<float>(kTopWidth) - barAreaW - 6.f +
                        i * (barAreaW / 16.f);
        const float t = i / 15.f;
        const u8 r = 0xFF;
        const u8 g = static_cast<u8>(0x5C + (0xB8 - 0x5C) * t);
        const u8 b = static_cast<u8>(0x93 + (0x6C - 0x93) * t);
        C2D_DrawRectSolid(x, baseY - h, 0.6f, barW, h,
                          C2D_Color32(r, g, b, 0xE0));
    }
}

void Ui::drawDimOverlay(App& app) {
    if (app.settings().nightDim) {
        C2D_DrawRectSolid(0.f, 0.f, 0.95f, static_cast<float>(kTopWidth),
                          static_cast<float>(kTopHeight), palette::Dim);
    }
}

// ---------------------------------------------------------------------------
// Bottom screen
// ---------------------------------------------------------------------------
void Ui::renderBottom(App& app) {
    // Tab bar.
    const float tabW = kBottomW / 3.f;
    const char* labels[static_cast<int>(Tab::Count)] = { "Focus", "Music",
                                                         "Ambience" };
    for (int i = 0; i < static_cast<int>(Tab::Count); ++i) {
        const bool active = static_cast<int>(tab_) == i;
        C2D_DrawRectSolid(i * tabW, 0.f, 0.3f, tabW, kTabBarH,
                          active ? palette::SurfaceAlt : palette::Surface);
        if (active) {
            C2D_DrawRectSolid(i * tabW, kTabBarH - 3.f, 0.4f, tabW, 3.f,
                              palette::Sakura);
        }
        C2D_TextBufClear(textBuf_);
        C2D_Text text;
        C2D_TextParse(&text, textBuf_, labels[i]);
        const float scale = c2dScaleForPx(14.f);
        float width = 0.f;
        measureText(text, scale, scale, &width);
        C2D_DrawText(&text,
                     C2D_AtBaseline | C2D_WithColor,
                     i * tabW + (tabW - width) / 2.f, 21.f, 0.4f, scale, scale,
                     active ? palette::TextPrimary : palette::TextSecondary);
    }

    switch (tab_) {
        case Tab::Focus:    renderFocusTab(app); break;
        case Tab::Music:    renderMusicTab(app); break;
        case Tab::Ambience: renderAmbienceTab(app); break;
        default: break;
    }

    drawCreditsFooter();
}

void Ui::drawHeader(const char* title) {
    drawTextAt(textBuf_, title, kMargin, 34.f, 0.4f, 16.f, palette::TextPrimary);
}

void Ui::drawPillButton(const HitRect& r, const char* label, u32 accent,
                        bool active) {
    const u32 bg = active ? accent : palette::SurfaceAlt;
    C2D_DrawRectSolid(r.x, r.y, 0.3f, r.w, r.h, bg);
    drawCircleSolid(r.x + r.h / 2.f, r.y + r.h / 2.f, 0.3f, r.h / 2.f, bg);
    drawCircleSolid(r.x + r.w - r.h / 2.f, r.y + r.h / 2.f, 0.3f, r.h / 2.f, bg);

    C2D_TextBufClear(textBuf_);
    C2D_Text text;
    C2D_TextParse(&text, textBuf_, label);
    const float scale = c2dScaleForPx(15.f);
    float width = 0.f;
    measureText(text, scale, scale, &width);
    C2D_DrawText(&text,
                 C2D_AtBaseline | C2D_WithColor,
                 r.x + (r.w - width) / 2.f, r.y + r.h / 2.f + 5.f, 0.4f, scale,
                 scale, active ? palette::Background : palette::TextPrimary);
}

void Ui::drawChip(const HitRect& r, const char* label, bool active) {
    C2D_DrawRectSolid(r.x, r.y, 0.3f, r.w, r.h,
                      active ? palette::Sakura : palette::SurfaceAlt);
    C2D_TextBufClear(textBuf_);
    C2D_Text text;
    C2D_TextParse(&text, textBuf_, label);
    const float scale = c2dScaleForPx(11.f);
    float width = 0.f;
    measureText(text, scale, scale, &width);
    C2D_DrawText(&text,
                 C2D_AtBaseline | C2D_WithColor,
                 r.x + (r.w - width) / 2.f, r.y + r.h / 2.f + 4.f, 0.4f, scale,
                 scale, active ? palette::Background : palette::TextSecondary);
}

void Ui::drawSlider(float x, float y, float w, float h, float value01,
                    u32 accent) {
    const float knobY = y + h / 2.f;
    C2D_DrawRectSolid(x, knobY - 2.f, 0.3f, w, 4.f, palette::SurfaceBorder);
    C2D_DrawRectSolid(x, knobY - 2.f, 0.4f, w * clamp01(value01), 4.f, accent);
    drawCircleSolid(x + w * clamp01(value01), knobY, 0.5f, 7.f, accent);
}

void Ui::drawVolumeRow(App& app) {
    const AudioSnapshot snap = app.audio().copy();
    drawTextAt(textBuf_, "VOL", kMargin, 212.f, 0.4f, 11.f,
               palette::TextSecondary);
    drawSlider(kMargin + 30.f, 198.f, 210.f, 14.f,
               static_cast<float>(snap.volumePercent) / 100.f, palette::Sakura);

    char pct[8];
    std::snprintf(pct, sizeof(pct), "%d%%", snap.volumePercent);
    drawTextAt(textBuf_, pct, kBottomW - kMargin - 30.f, 212.f, 0.4f, 11.f,
               palette::TextSecondary);
}

void Ui::drawCreditsFooter() {
    C2D_TextBufClear(textBuf_);
    C2D_Text text;
    C2D_TextParse(&text, textBuf_, "CozyDock v1.0.0 — MikePinku (pinkythegawd)");
    const float scale = c2dScaleForPx(10.f);
    float width = 0.f;
    measureText(text, scale, scale, &width);
    C2D_DrawText(&text, C2D_AtBaseline | C2D_WithColor,
                 (kBottomW - width) / 2.f, static_cast<float>(kBottomH) - 4.f,
                 0.4f, scale, scale, palette::TextSecondary);
}

// ---------------------------------------------------------------------------
// Tab content renderers
// ---------------------------------------------------------------------------
void Ui::renderFocusTab(App& app) {
    const Pomodoro& pomo = app.pomodoro();

    drawHeader("Pomodoro");

    const bool idle = pomo.phase() == PomodoroPhase::Idle;
    const u32 accent =
        idle ? palette::Sakura
             : (pomo.phase() == PomodoroPhase::Focus ? palette::Amber
                                                     : palette::Mint);

    drawPillButton({ kMargin, 52.f, 145.f, 52.f },
                   idle ? "Start"
                        : (pomo.running() ? "Pause" : "Resume"),
                   accent, pomo.running());
    drawPillButton({ kBottomW - kMargin - 145.f, 52.f, 145.f, 52.f }, "Reset",
                   palette::SurfaceBorder, false);
    drawPillButton({ kMargin + 50.f, 116.f, 210.f, 38.f }, "Skip Phase",
                   palette::SurfaceBorder, false);

    const float chipW = 300.f / 3.f;
    for (int i = 0; i < 3; ++i) {
        const bool active = app.settings().focusMinutes == kPresets[i].f &&
                            app.settings().shortBreakMinutes == kPresets[i].s;
        drawChip({ kMargin + i * chipW, 168.f, chipW - 4.f, 30.f },
                 kPresets[i].label, active);
    }

    char stats[72];
    std::snprintf(stats, sizeof(stats), "Today: %d pomodoro%s · %d min focused",
                  pomo.completedToday(), pomo.completedToday() == 1 ? "" : "s",
                  pomo.totalMinutesFocused());
    C2D_TextBufClear(textBuf_);
    C2D_Text text;
    C2D_TextParse(&text, textBuf_, stats);
    const float scale = c2dScaleForPx(11.f);
    float width = 0.f;
    measureText(text, scale, scale, &width);
    C2D_DrawText(&text, C2D_AtBaseline | C2D_WithColor,
                 (kBottomW - width) / 2.f, 214.f, 0.4f, scale, scale,
                 palette::TextSecondary);
}

void Ui::renderMusicTab(App& app) {
    const AudioSnapshot snap = app.audio().copy();

    drawHeader(snap.source == AudioSource::RadioStream ? "Lo-Fi Radio"
                                                       : "Local MP3s");

    drawPillButton({ kMargin, 36.f, 145.f, 28.f }, "Local MP3s",
                   palette::SurfaceBorder, snap.source == AudioSource::LocalFile);
    drawPillButton({ kBottomW - kMargin - 145.f, 36.f, 145.f, 28.f },
                   "Lo-Fi Radio", palette::SurfaceBorder,
                   snap.source == AudioSource::RadioStream);

    const float rowY = 76.f;
    drawPillButton({ kMargin, rowY, 60.f, 44.f }, "|<", palette::SurfaceBorder,
                   false);
    drawPillButton({ kMargin + 70.f, rowY - 6.f, 84.f, 56.f },
                   snap.transport == AudioTransport::Playing
                       ? "II"
                       : (snap.transport == AudioTransport::Paused ? "II" : ">"),
                   palette::Sakura, snap.transport == AudioTransport::Playing);
    drawPillButton({ kMargin + 164.f, rowY, 60.f, 44.f }, ">|",
                   palette::SurfaceBorder, false);
    drawPillButton({ kBottomW - kMargin - 40.f, rowY, 40.f, 44.f }, "S",
                   palette::SurfaceBorder, app.settings().shuffle);

    // Playlist preview rows.
    C2D_DrawRectSolid(0.f, 132.f, 0.3f, kBottomW, 52.f, palette::Surface);
    const bool radio = snap.source == AudioSource::RadioStream;
    char row0[64];
    char row1[64];
    if (radio) {
        std::snprintf(row0, sizeof(row0), "%d station%s in stations.json",
                      snap.stationCount, snap.stationCount == 1 ? "" : "s");
        std::snprintf(row1, sizeof(row1), "Now: %s",
                      snap.nowPlaying.c_str());
    } else if (snap.playlistCount == 0) {
        std::snprintf(row0, sizeof(row0),
                      "Put .mp3 files in /3ds/CozyDock/music/");
        std::snprintf(row1, sizeof(row1),
                      "or tune a radio station instead");
    } else {
        std::snprintf(row0, sizeof(row0), "%d local track%s",
                      snap.playlistCount, snap.playlistCount == 1 ? "" : "s");
        std::snprintf(row1, sizeof(row1), "Now: %s",
                      snap.nowPlaying.c_str());
    }
    drawTextAt(textBuf_, row0, kMargin, 144.f, 0.4f, 11.f,
               palette::TextSecondary);
    drawTextAt(textBuf_, row1, kMargin, 162.f, 0.4f, 11.f, palette::Sakura);

    drawVolumeRow(app);
}

void Ui::renderAmbienceTab(App& app) {
    drawHeader("Ambience & Display");

    const char* sceneNames[static_cast<int>(SceneId::Count)] = {
        "Rainy Tokyo", "Starry Sky", "Sunset Lo-Fi"
    };
    const float chipW = 96.f;
    for (int i = 0; i < static_cast<int>(SceneId::Count); ++i) {
        drawChip({ kMargin + i * (chipW + 6.f), 44.f, chipW, 34.f },
                 sceneNames[i],
                 static_cast<int>(app.settings().scene) == i);
    }

    drawPillButton({ kMargin, 92.f, 145.f, 34.f },
                   app.settings().hour24 ? "Clock: 24H" : "Clock: 12H",
                   palette::SurfaceBorder, app.settings().hour24);
    drawPillButton({ kBottomW - kMargin - 145.f, 92.f, 145.f, 34.f },
                   app.settings().nightDim ? "Night Dim: ON" : "Night Dim: OFF",
                   palette::Amber, app.settings().nightDim);

    drawPillButton({ kMargin, 138.f, 300.f, 36.f }, "Turn Off Bottom Screen",
                   palette::SurfaceBorder, false);

    drawTextAt(textBuf_, "CozyDock v1.0.0 · MIT · lo-fi desk companion",
               (kBottomW - 180.f) / 2.f, 196.f, 0.4f, 10.f,
               palette::TextSecondary);
}

} // namespace cozy
