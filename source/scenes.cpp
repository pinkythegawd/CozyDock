// ============================================================================
//  CozyDock — scenes.cpp
//  Procedural citro2d backdrops: Rainy Tokyo / Starry Sky / Sunset Lo-Fi.
//  Author: MikePinku (pinkythegawd)  |  License: MIT
// ============================================================================
#include "scenes.hpp"

#include <3ds.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace cozy {

namespace {

// Lo-Fi scene palette.
const u32 kTokyoNightTop   = C2D_Color32(0x14, 0x16, 0x2B, 0xFF);
const u32 kTokyoNightBot   = C2D_Color32(0x0A, 0x0C, 0x18, 0xFF);
const u32 kTokyoSilhouette = C2D_Color32(0x08, 0x0A, 0x14, 0xFF);
const u32 kTokyoRain       = C2D_Color32(0x9F, 0xB8, 0xD8, 0xFF);
const u32 kLampWarm        = C2D_Color32(0xFF, 0xC8, 0x7A, 0xFF);

const u32 kStarSkyTop      = C2D_Color32(0x08, 0x0B, 0x1D, 0xFF);
const u32 kStarSkyBot      = C2D_Color32(0x14, 0x18, 0x33, 0xFF);
const u32 kStarCore        = C2D_Color32(0xF8, 0xF8, 0xF2, 0xFF);
const u32 kStarPink        = C2D_Color32(0xFF, 0x8C, 0xB4, 0xFF);

const u32 kSunsetTop       = C2D_Color32(0x35, 0x1C, 0x3E, 0xFF);
const u32 kSunsetMid       = C2D_Color32(0x7A, 0x2E, 0x52, 0xFF);
const u32 kSunsetLow       = C2D_Color32(0xC8, 0x5A, 0x5E, 0xFF);
const u32 kSunsetHorizon   = C2D_Color32(0xF2, 0x9E, 0x74, 0xFF);
const u32 kSunsetDesk      = C2D_Color32(0x14, 0x10, 0x20, 0xFF);
const u32 kMoteColor       = C2D_Color32(0xFF, 0xD1, 0xA0, 0xFF);

float clamp01(float v) { return std::clamp(v, 0.0f, 1.0f); }

// citro2d has no circle primitive; circles are ellipses with w == h,
// positioned from their top-left corner.
void drawCircleSolid(float cx, float cy, float z, float radius, u32 color) {
    C2D_DrawEllipseSolid(cx - radius, cy - radius, z, radius * 2.f,
                         radius * 2.f, color);
}

// Vertical gradient drawn as horizontal slices (fast enough for one pass
// per frame on the top screen, ~40 slices).
void drawVerticalGradient(u32 top, u32 bottom, int height) {
    constexpr int kSlices = 40;
    const int sliceH = height / kSlices + 1;
    for (int i = 0; i < kSlices; ++i) {
        const float t = static_cast<float>(i) / (kSlices - 1);
        const u8 topR = static_cast<u8>(top & 0xFF);
        const u8 topG = static_cast<u8>((top >> 8) & 0xFF);
        const u8 topB = static_cast<u8>((top >> 16) & 0xFF);
        const u8 botR = static_cast<u8>(bottom & 0xFF);
        const u8 botG = static_cast<u8>((bottom >> 8) & 0xFF);
        const u8 botB = static_cast<u8>((bottom >> 16) & 0xFF);
        const u8 r = static_cast<u8>(topR + (botR - topR) * t);
        const u8 g = static_cast<u8>(topG + (botG - topG) * t);
        const u8 b = static_cast<u8>(topB + (botB - topB) * t);
        C2D_DrawRectSolid(0, static_cast<float>(i * sliceH), 0.0f,
                          static_cast<float>(kTopWidth),
                          static_cast<float>(sliceH),
                          C2D_Color32(r, g, b, 0xFF));
    }
}

} // namespace

void Scenes::init(SceneId initial) {
    scene_ = initial;
    reseed();
}

void Scenes::switchScene(SceneId id) {
    if (id == scene_ || id < SceneId::RainyTokyo || id >= SceneId::Count) return;
    scene_ = id;
    time_ = 0.f;
    reseed();
}

void Scenes::reseed() {
    std::uniform_real_distribution<float> unit(0.0f, 1.0f);

    for (RainDrop& d : rain_) {
        d.x = unit(rng_) * static_cast<float>(kTopWidth);
        d.y = unit(rng_) * static_cast<float>(kTopHeight);
        d.speed = 240.f + unit(rng_) * 200.f;
        d.length = 6.f + unit(rng_) * 10.f;
        d.alpha = 0.25f + unit(rng_) * 0.45f;
    }
    for (PixelMote& s : stars_) {
        s.x = unit(rng_) * static_cast<float>(kTopWidth);
        s.y = unit(rng_) * static_cast<float>(kTopHeight * 0.72f);
        s.phase = unit(rng_) * 6.2831853f;
        s.speed = 0.6f + unit(rng_) * 2.0f;
        s.size = unit(rng_) > 0.82f ? 2.0f : 1.0f;
    }
    for (PixelMote& m : motes_) {
        m.x = unit(rng_) * static_cast<float>(kTopWidth);
        m.y = unit(rng_) * static_cast<float>(kTopHeight);
        m.phase = unit(rng_) * 6.2831853f;
        m.speed = 6.f + unit(rng_) * 14.f;    // slow upward drift
        m.size = 1.0f + unit(rng_) * 1.5f;
    }
    // Skyline: two rows of blocky buildings with a handful of lit windows.
    float x = 0.f;
    int lampIdx = 0;
    for (int b = 0; b < 14 && x < static_cast<float>(kTopWidth); ++b) {
        const float w = 18.f + unit(rng_) * 34.f;
        const float h = 40.f + unit(rng_) * 78.f;
        const float baseY = static_cast<float>(kTopHeight) - 58.f - h;
        for (int wy = 0; wy < 3 && lampIdx < kMaxLamps; ++wy) {
            for (int wx = 0; wx < 3 && lampIdx < kMaxLamps; ++wx) {
                if (unit(rng_) > 0.34f) {
                    lamps_[lampIdx].x = x + 4.f + wx * (w / 3.4f);
                    lamps_[lampIdx].y = baseY + 8.f + wy * (h / 4.4f);
                    lamps_[lampIdx].w = 3.f;
                    lamps_[lampIdx].h = 4.f;
                    lamps_[lampIdx].phase = unit(rng_) * 6.2831853f;
                    ++lampIdx;
                }
            }
        }
        x += w + unit(rng_) * 6.f;
    }
    for (int i = lampIdx; i < kMaxLamps; ++i) {
        lamps_[i] = SkylineLamp {};   // inactive (w == 0)
    }
}

void Scenes::update(float dt) {
    time_ += dt;

    if (scene_ == SceneId::RainyTokyo) {
        for (RainDrop& d : rain_) {
            d.y += d.speed * dt;
            if (d.y > kTopHeight + d.length) {
                d.y = -d.length;
                d.x = static_cast<float>(std::rand() % kTopWidth);
            }
        }
    } else if (scene_ == SceneId::StarrySky) {
        // Stars twinkle in place; nothing to integrate.
    } else if (scene_ == SceneId::SunsetLoFi) {
        for (PixelMote& m : motes_) {
            m.y -= m.speed * dt;
            m.x += std::sin(time_ * 0.8f + m.phase) * 4.f * dt;
            if (m.y < -4.f) {
                m.y = static_cast<float>(kTopHeight) + 4.f;
                m.x = static_cast<float>(std::rand() % kTopWidth);
            }
        }
    }
}

void Scenes::draw() {
    switch (scene_) {
        case SceneId::RainyTokyo: drawRainyTokyo(time_); break;
        case SceneId::StarrySky:  drawStarrySky(time_); break;
        case SceneId::SunsetLoFi: drawSunsetLoFi(time_); break;
        default: break;
    }
}

// ---------------------------------------------------------------------------
// Rainy Tokyo
// ---------------------------------------------------------------------------
void Scenes::drawRainyTokyo(float t) {
    drawVerticalGradient(kTokyoNightTop, kTokyoNightBot, kTopHeight);

    // Soft moon glow, upper right.
    const float glow = 0.6f + 0.4f * std::sin(t * 0.35f);
    drawCircleSolid(330.f, 42.f, 0.f, 26.f,
                        C2D_Color32(0xE8, 0xEC, 0xF8, static_cast<u8>(28 * glow + 18)));
    drawCircleSolid(330.f, 42.f, 0.f, 11.f,
                        C2D_Color32(0xEC, 0xEE, 0xFA, static_cast<u8>(160)));

    drawSkyline();

    // Rain streaks.
    for (const RainDrop& d : rain_) {
        const u8 a = static_cast<u8>(d.alpha * 255.f);
        C2D_DrawRectSolid(d.x, d.y, 0.f, 1.2f, d.length,
                          C2D_Color32(0x9F, 0xB8, 0xD8, a));
    }

    // Puddle shimmer along the bottom edge.
    const float shimmer = 0.5f + 0.5f * std::sin(t * 2.0f);
    C2D_DrawRectSolid(0.f, static_cast<float>(kTopHeight - 8), 0.f,
                      static_cast<float>(kTopWidth), 8.f,
                      C2D_Color32(0x9F, 0xB8, 0xD8, static_cast<u8>(14 + 10 * shimmer)));
}

void Scenes::drawSkyline() {
    C2D_DrawRectSolid(0.f, static_cast<float>(kTopHeight - 62), 0.f,
                      static_cast<float>(kTopWidth), 62.f, kTokyoSilhouette);
    for (const SkylineLamp& l : lamps_) {
        if (l.w <= 0.f) continue;
        const float flicker = 0.55f + 0.45f * std::sin(time_ * 0.9f + l.phase);
        C2D_DrawRectSolid(l.x, l.y, 0.f, l.w, l.h,
                          C2D_Color32(0xFF, 0xC8, 0x7A,
                                      static_cast<u8>(90 + 120 * flicker)));
    }
}

// ---------------------------------------------------------------------------
// Starry Sky
// ---------------------------------------------------------------------------
void Scenes::drawStarrySky(float t) {
    drawVerticalGradient(kStarSkyTop, kStarSkyBot, kTopHeight);

    // Milky-way band: a wide translucent diagonal wash.
    for (int i = 0; i < 6; ++i) {
        const float y = 40.f + i * 16.f;
        C2D_DrawRectSolid(0.f, y, 0.f, static_cast<float>(kTopWidth), 10.f,
                          C2D_Color32(0x50, 0x5C, 0xA8, 0x14));
    }

    for (const PixelMote& s : stars_) {
        const float tw = 0.35f + 0.65f * (0.5f + 0.5f * std::sin(t * s.speed + s.phase));
        const u8 a = static_cast<u8>(clamp01(tw) * 235.f);
        C2D_DrawRectSolid(s.x, s.y, 0.f, s.size, s.size,
                          C2D_Color32(0xF8, 0xF8, 0xF2, a));
        // Occasional pink star for the MikePinku signature.
        if (s.size > 1.5f) {
            C2D_DrawRectSolid(s.x - 1.f, s.y - 1.f, 0.f, s.size + 2.f, s.size + 2.f,
                              C2D_Color32(0xFF, 0x8C, 0xB4, static_cast<u8>(a / 6)));
        }
    }

    // Crescent moon.
    drawCircleSolid(84.f, 58.f, 0.f, 16.f,
                        C2D_Color32(0xF2, 0xF4, 0xFF, 0xE8));
    drawCircleSolid(91.f, 53.f, 0.f, 14.f, kStarSkyTop);
}

// ---------------------------------------------------------------------------
// Sunset Lo-Fi
// ---------------------------------------------------------------------------
void Scenes::drawSunsetLoFi(float t) {
    drawVerticalGradient(kSunsetTop, kSunsetLow, kTopHeight);

    // Horizon warm band.
    for (int i = 0; i < 5; ++i) {
        C2D_DrawRectSolid(0.f, static_cast<float>(kTopHeight - 118 + i * 10), 0.f,
                          static_cast<float>(kTopWidth), 10.f,
                          C2D_Color32(0xF2, 0x9E, 0x74, 0x18 + static_cast<u8>(i * 6)));
    }

    // Setting sun with breathing glow.
    const float pulse = 0.75f + 0.25f * std::sin(t * 0.9f);
    drawCircleSolid(200.f, 118.f, 0.f, 46.f,
                        C2D_Color32(0xFF, 0xB8, 0x6C, static_cast<u8>(40 * pulse)));
    drawCircleSolid(200.f, 118.f, 0.f, 26.f, kSunsetHorizon);

    // Desk silhouette with a small plant + mug.
    C2D_DrawRectSolid(0.f, static_cast<float>(kTopHeight - 64), 0.f,
                      static_cast<float>(kTopWidth), 64.f, kSunsetDesk);
    // Mug.
    C2D_DrawRectSolid(64.f, static_cast<float>(kTopHeight - 78), 0.f, 14.f, 16.f,
                      C2D_Color32(0x26, 0x22, 0x38, 0xFF));
    drawCircleSolid(71.f, static_cast<float>(kTopHeight - 62), 0.f, 6.f,
                        C2D_Color32(0x26, 0x22, 0x38, 0xFF));
    // Steam curls from the mug (three drifting sine ribbons).
    for (int i = 0; i < 3; ++i) {
        const float phase = t * 1.4f + i * 2.1f;
        for (int j = 0; j < 10; ++j) {
            const float px = 71.f + std::sin(phase + j * 0.7f) * (3.f + j * 0.4f);
            const float py = static_cast<float>(kTopHeight - 82) - j * 3.2f;
            const u8 a = static_cast<u8>(std::max(0.f, 60.f - j * 6.f));
            C2D_DrawRectSolid(px, py, 0.f, 1.6f, 1.6f,
                              C2D_Color32(0xF8, 0xF8, 0xF2, a));
        }
    }
    // Small potted plant.
    C2D_DrawRectSolid(312.f, static_cast<float>(kTopHeight - 82), 0.f, 12.f, 20.f,
                      C2D_Color32(0x2A, 0x24, 0x40, 0xFF));
    C2D_DrawRectSolid(315.f, static_cast<float>(kTopHeight - 96), 0.f, 2.5f, 16.f,
                      C2D_Color32(0x3C, 0x6E, 0x4E, 0xFF));
    C2D_DrawRectSolid(309.f, static_cast<float>(kTopHeight - 90), 0.f, 8.f, 2.5f,
                      C2D_Color32(0x4C, 0x8E, 0x5E, 0xFF));
    C2D_DrawRectSolid(314.f, static_cast<float>(kTopHeight - 100), 0.f, 2.5f, 8.f,
                      C2D_Color32(0x4C, 0x8E, 0x5E, 0xFF));

    // Floating dust motes catch the sunset light.
    for (const PixelMote& m : motes_) {
        const float tw = 0.4f + 0.6f * (0.5f + 0.5f * std::sin(t * 1.6f + m.phase));
        C2D_DrawRectSolid(m.x, m.y, 0.f, m.size, m.size,
                          C2D_Color32(0xFF, 0xD1, 0xA0,
                                      static_cast<u8>(clamp01(tw) * 110.f)));
    }
}

} // namespace cozy
