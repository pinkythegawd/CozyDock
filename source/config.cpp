// ============================================================================
//  CozyDock — config.cpp
//  jansson-backed settings/stations persistence + local music discovery.
//  Author: MikePinku (pinkythegawd)  |  License: MIT
// ============================================================================
#include "config.hpp"

#include <3ds.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <dirent.h>

#include <jansson.h>
#include <sys/stat.h>
#include <sys/types.h>

#include "logger.hpp"

namespace cozy {

namespace {

// Parses "on"/"off"/true/false-agnostic booleans defensively.
bool jsonBool(json_t* obj, const char* key, bool fallback) {
    json_t* v = json_object_get(obj, key);
    if (!v) return fallback;
    if (json_is_boolean(v)) return json_is_true(v);
    if (json_is_integer(v)) return json_integer_value(v) != 0;
    return fallback;
}

int jsonInt(json_t* obj, const char* key, int fallback, int lo, int hi) {
    json_t* v = json_object_get(obj, key);
    if (!v || !json_is_integer(v)) return fallback;
    int value = static_cast<int>(json_integer_value(v));
    if (value < lo) value = lo;
    if (value > hi) value = hi;
    return value;
}

std::string jsonString(json_t* obj, const char* key,
                       const std::string& fallback) {
    json_t* v = json_object_get(obj, key);
    if (!v || !json_is_string(v)) return fallback;
    const char* raw = json_string_value(v);
    return raw ? std::string(raw) : fallback;
}

bool isMp3Name(const char* name) {
    const size_t len = std::strlen(name);
    if (len < 4) return false;
    const char* ext = name + len - 4;
    if (ext[0] != '.') return false;
    return std::tolower(static_cast<unsigned char>(ext[1])) == 'm' &&
           std::tolower(static_cast<unsigned char>(ext[2])) == 'p' &&
           std::tolower(static_cast<unsigned char>(ext[3])) == '3';
}

} // namespace

void ensureAppDirectories() {
    // stdio on 3DS is mounted on the SD card, so mkdir() hits sdmc: directly.
    // mkdir() already succeeds silently when the directory exists; we only
    // surface unexpected failures.
    if (mkdir("sdmc:/3ds", 0777) != 0 && errno != EEXIST) {
        Logger::warn("could not create %s: errno=%d", "/3ds", errno);
    }
    if (mkdir("sdmc:/3ds/CozyDock", 0777) != 0 && errno != EEXIST) {
        Logger::warn("could not create %s: errno=%d", kAppDir, errno);
    }
    if (mkdir("sdmc:/3ds/CozyDock/music", 0777) != 0 && errno != EEXIST) {
        Logger::warn("could not create music dir: errno=%d", errno);
    }
}

void Settings::load() {
    FILE* f = std::fopen(kSettingsPath, "rb");
    if (!f) {
        Logger::info("settings.json absent; using defaults");
        return;
    }
    std::fseek(f, 0, SEEK_END);
    long size = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (size <= 0 || size > (64 * 1024)) {
        std::fclose(f);
        Logger::warn("settings.json has implausible size, ignoring");
        return;
    }
    std::string buffer(static_cast<size_t>(size), '\0');
    const size_t read = std::fread(&buffer[0], 1, buffer.size(), f);
    std::fclose(f);
    buffer.resize(read);

    json_error_t err;
    json_t* root = json_loads(buffer.c_str(), 0, &err);
    if (!root || !json_is_object(root)) {
        Logger::warn("settings.json parse error: %s", err.text);
        if (root) json_decref(root);
        return;
    }

    int sceneIdx = jsonInt(root, "scene", static_cast<int>(SceneId::RainyTokyo),
                           0, static_cast<int>(SceneId::Count) - 1);
    scene = static_cast<SceneId>(sceneIdx);
    hour24 = jsonBool(root, "hour24", hour24);
    nightDim = jsonBool(root, "nightDim", nightDim);
    bottomScreenOff = jsonBool(root, "bottomScreenOff", false);
    volume = jsonInt(root, "volume", volume, 0, 100);
    shuffle = jsonBool(root, "shuffle", shuffle);
    focusMinutes = jsonInt(root, "focusMinutes", focusMinutes, 1, 180);
    shortBreakMinutes = jsonInt(root, "shortBreakMinutes",
                                shortBreakMinutes, 1, 60);
    longBreakMinutes = jsonInt(root, "longBreakMinutes",
                               longBreakMinutes, 1, 120);
    pomodorosPerSet = jsonInt(root, "pomodorosPerSet", pomodorosPerSet, 1, 12);

    json_decref(root);
    Logger::info("settings loaded from %s", kSettingsPath);
}

void Settings::save() const {
    json_t* root = json_object();
    if (!root) return;
    json_object_set_new(root, "scene", json_integer(static_cast<int>(scene)));
    json_object_set_new(root, "hour24", json_boolean(hour24));
    json_object_set_new(root, "nightDim", json_boolean(nightDim));
    json_object_set_new(root, "bottomScreenOff", json_boolean(bottomScreenOff));
    json_object_set_new(root, "volume", json_integer(volume));
    json_object_set_new(root, "shuffle", json_boolean(shuffle));
    json_object_set_new(root, "focusMinutes", json_integer(focusMinutes));
    json_object_set_new(root, "shortBreakMinutes",
                        json_integer(shortBreakMinutes));
    json_object_set_new(root, "longBreakMinutes",
                        json_integer(longBreakMinutes));
    json_object_set_new(root, "pomodorosPerSet", json_integer(pomodorosPerSet));

    char* dumped = json_dumps(root, JSON_INDENT(2));
    json_decref(root);
    if (!dumped) {
        Logger::error("settings.json serialization failed");
        return;
    }
    FILE* f = std::fopen(kSettingsPath, "wb");
    if (!f) {
        Logger::error("cannot open %s for writing", kSettingsPath);
        std::free(dumped);
        return;
    }
    std::fwrite(dumped, 1, std::strlen(dumped), f);
    std::fclose(f);
    std::free(dumped);
    Logger::info("settings saved");
}

void Stations::saveDefault() const {
    json_t* root = json_array();
    for (const RadioStation& st : stations_) {
        json_t* entry = json_object();
        json_object_set_new(entry, "name", json_string(st.name.c_str()));
        json_object_set_new(entry, "url", json_string(st.url.c_str()));
        json_array_append_new(root, entry);
    }
    char* dumped = json_dumps(root, JSON_INDENT(2));
    json_decref(root);
    if (!dumped) return;
    FILE* f = std::fopen(kStationsPath, "wb");
    if (f) {
        std::fwrite(dumped, 1, std::strlen(dumped), f);
        std::fclose(f);
    }
    std::free(dumped);
}

void Stations::load() {
    // Cozy defaults so first boot is pleasant even with no stations.json.
    stations_.clear();
    stations_.push_back({"lofi-24/7 (SomaFM Folk Favourites)",
                         "http://ice1.somafm.com/folkfavourites-128-mp3"});
    stations_.push_back({"Lofi Beats to Chill To",
                         "http://ice1.somafm.com/liquiddub-128-mp3"});
    stations_.push_back({"Cafe Ambient",
                         "http://ice1.somafm.com/spacestation-128-mp3"});

    FILE* f = std::fopen(kStationsPath, "rb");
    if (!f) {
        Logger::info("stations.json absent; writing cozy defaults");
        saveDefault();
        return;
    }
    std::fseek(f, 0, SEEK_END);
    long size = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (size <= 0 || size > (256 * 1024)) {
        std::fclose(f);
        Logger::warn("stations.json implausible size, defaults kept");
        return;
    }
    std::string buffer(static_cast<size_t>(size), '\0');
    const size_t read = std::fread(&buffer[0], 1, buffer.size(), f);
    std::fclose(f);
    buffer.resize(read);

    json_error_t err;
    json_t* root = json_loads(buffer.c_str(), 0, &err);
    if (!root || !json_is_array(root)) {
        Logger::warn("stations.json parse error: %s", err.text);
        if (root) json_decref(root);
        return;
    }

    std::vector<RadioStation> parsed;
    const size_t count = json_array_size(root);
    for (size_t i = 0; i < count; ++i) {
        json_t* item = json_array_get(root, i);
        if (!item || !json_is_object(item)) continue;
        RadioStation st;
        st.name = jsonString(item, "name", "Unnamed Station");
        st.url = jsonString(item, "url", "");
        if (!st.url.empty()) parsed.push_back(std::move(st));
    }
    json_decref(root);

    if (!parsed.empty()) {
        stations_ = std::move(parsed);
        Logger::info("loaded %d radio stations", static_cast<int>(stations_.size()));
    }
}

void MusicLibrary::rescan() {
    tracks_.clear();
    DIR* dir = opendir(kMusicDir);
    if (!dir) {
        Logger::warn("cannot open %s (no local MP3s yet)", kMusicDir);
        return;
    }
    // NOTE: d_type availability differs between libc ports; stat() is the
    // portable regular-file check and keeps directories named "x.mp3" out.
    while (dirent* entry = readdir(dir)) {
        if (!isMp3Name(entry->d_name)) continue;
        std::string full = std::string(kMusicDir) + "/" + entry->d_name;
        struct stat st {};
        if (::stat(full.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) continue;
        tracks_.push_back(std::move(full));
    }
    closedir(dir);
    std::sort(tracks_.begin(), tracks_.end());
    Logger::info("music library: %d local track(s)",
                 static_cast<int>(tracks_.size()));
}

std::string trackDisplayName(const std::string& pathOrUrl) {
    // For a radio URL keep just the host/path tail; for a file drop the ext.
    const size_t slash = pathOrUrl.find_last_of('/');
    std::string base = (slash == std::string::npos) ? pathOrUrl
                                                    : pathOrUrl.substr(slash + 1);
    const size_t dot = base.find_last_of('.');
    if (dot != std::string::npos &&
        (base.compare(dot, 4, ".mp3") == 0 || base.compare(dot, 4, ".MP3") == 0)) {
        base.resize(dot);
    }
    if (base.empty()) base = pathOrUrl;
    return base;
}

} // namespace cozy
