// ============================================================================
//  CozyDock — scenes.hpp
//  Procedural 60 FPS animated top-screen backdrops rendered with citro2d.
//  Three themes: Rainy Tokyo, Starry Sky, Sunset Lo-Fi.
//  Author: MikePinku (pinkythegawd)  |  License: MIT
// ============================================================================
#pragma once

#include <3ds.h>
#include <citro2d.h>

#include <array>
#include <random>

#include "config.hpp"

namespace cozy {

// Top screen logical resolution.
constexpr int kTopWidth  = 400;
constexpr int kTopHeight = 240;

// A single falling-rain particle (Rainy Tokyo).
struct RainDrop {
    float x = 0.f, y = 0.f;
    float speed = 0.f;
    float length = 0.f;
    float alpha = 0.f;
};

// A twinkling star (Starry Sky) or floating dust mote (Sunset Lo-Fi).
struct PixelMote {
    float x = 0.f, y = 0.f;
    float phase = 0.f;       // twinkle phase
    float speed = 0.f;       // twinkle speed / drift speed
    float size = 1.f;
};

// City-window lamp for the Tokyo skyline silhouette; each lamp flickers
// slowly so the skyline feels alive.
struct SkylineLamp {
    float x = 0.f, y = 0.f;
    float w = 0.f, h = 0.f;
    float phase = 0.f;
};

class Scenes {
public:
    static constexpr int kMaxRain   = 90;  // kept light for Old 3DS
    static constexpr int kMaxStars  = 70;
    static constexpr int kMaxMotes  = 34;
    static constexpr int kMaxLamps  = 48;

    void init(SceneId initial);
    void switchScene(SceneId id);
    SceneId currentScene() const { return scene_; }

    // Advance particle simulation; dt in seconds (capped by caller at 1/20).
    void update(float dt);
    // Draw the full-screen backdrop into the current C2D target.
    void draw();

private:
    void reseed();
    void drawRainyTokyo(float t);
    void drawStarrySky(float t);
    void drawSunsetLoFi(float t);
    void drawSkyline();

    SceneId scene_ = SceneId::RainyTokyo;
    float time_ = 0.f;

    std::array<RainDrop, kMaxRain>  rain_ {};
    std::array<PixelMote, kMaxStars> stars_ {};
    std::array<PixelMote, kMaxMotes> motes_ {};
    std::array<SkylineLamp, kMaxLamps> lamps_ {};

    // Deterministic pseudo-randomness for reseeding; mt19937 is cheap enough
    // since reseeding happens only on scene switches.
    std::mt19937 rng_ { 9001u };
};

} // namespace cozy
