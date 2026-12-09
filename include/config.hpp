// ============================================================================
//  CozyDock — config.hpp
//  Settings persistence, radio station presets and local music discovery.
//  JSON backend: jansson. Root: sdmc:/3ds/CozyDock/
//  Author: MikePinku (pinkythegawd)  |  License: MIT
// ============================================================================
#pragma once

#include <string>
#include <vector>

#include "logger.hpp"

namespace cozy {

// Root of every CozyDock artefact on the SD card.
constexpr const char* kAppDir        = "sdmc:/3ds/CozyDock";
constexpr const char* kSettingsPath  = "sdmc:/3ds/CozyDock/settings.json";
constexpr const char* kStationsPath  = "sdmc:/3ds/CozyDock/stations.json";
constexpr const char* kStatsPath     = "sdmc:/3ds/CozyDock/stats.json";
constexpr const char* kMusicDir      = "sdmc:/3ds/CozyDock/music";
constexpr const char* kErrorLogPath  = "sdmc:/3ds/CozyDock/error.log";
constexpr const char* kDspFirmwarePath = "sdmc:/3ds/dspfirm.cdc";

// Procedural top-screen scenes (indices must match Scenes::render()).
enum class SceneId : int {
    RainyTokyo = 0,
    StarrySky  = 1,
    SunsetLoFi = 2,
    Count      = 3,
};

// All user-tweakable options persisted in settings.json.
struct Settings {
    SceneId scene          = SceneId::RainyTokyo;
    bool hour24            = false;   // 12h clock by default
    bool nightDim          = false;   // dark overlay on the top screen
    bool bottomScreenOff   = false;   // gspLcd backlight toggle
    int  volume            = 70;      // ndsp master volume, 0..100
    bool shuffle           = false;   // local MP3 playback shuffle

    // Pomodoro durations in minutes.
    int focusMinutes       = 25;
    int shortBreakMinutes  = 5;
    int longBreakMinutes   = 15;
    int pomodorosPerSet    = 4;       // long break after N focus sessions

    // Load from SD (falls back to defaults when the file is missing/corrupt).
    void load();
    // Persist to SD. Failures are logged but never fatal.
    void save() const;
};

// One Icecast / Shoutcast internet radio preset.
struct RadioStation {
    std::string name;
    std::string url;
};

// Loader for stations.json. Ships a few cozy defaults when the file is absent.
class Stations {
public:
    void load();
    void saveDefault() const;
    const std::vector<RadioStation>& items() const { return stations_; }

private:
    std::vector<RadioStation> stations_;
};

// Local MP3 discovery inside sdmc:/3ds/CozyDock/music/.
class MusicLibrary {
public:
    // Enumerates *.mp3 (case-insensitive) under kMusicDir, sorted by name.
    void rescan();
    const std::vector<std::string>& tracks() const { return tracks_; }
    bool empty() const { return tracks_.empty(); }

private:
    std::vector<std::string> tracks_;
};

// Creates sdmc:/3ds/CozyDock and its music subdirectory when missing.
void ensureAppDirectories();

// Small helper shared with the audio engine: extracts an MP3 stream title
// (file name without extension) for the Now-Playing ticker.
std::string trackDisplayName(const std::string& pathOrUrl);

} // namespace cozy
