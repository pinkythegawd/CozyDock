// ============================================================================
//  CozyDock — audio_engine.hpp
//  Dedicated-thread NDSP + libmpg123 player for local MP3s and
//  Icecast/Shoutcast internet radio streams (libcurl + mbedtls).
//
//  Architecture:
//    * UI thread   — issues commands (play/pause/next/volume), reads snapshot.
//    * Audio thread— mpg123 decode loop feeding double-buffered ndspWaveBufs.
//    * Net thread  — only for radio: libcurl pump into a 128 KB ring buffer.
//    * A tiny synthesised chime plays on ndsp channel 1 for Pomodoro alerts,
//      so timer alerts never fight the music channel.
//
//  Author: MikePinku (pinkythegawd)  |  License: MIT
// ============================================================================
#pragma once

// NOTE: include the umbrella 3ds.h first; individual libctru sub-headers do
// not carry their own extern "C" guards, which would break C++ linkage.
#include <3ds.h>
#include <3ds/ndsp/ndsp.h>

#include <array>
#include <atomic>
#include <string>
#include <vector>

#include "config.hpp"

namespace cozy {

// How the engine currently sources PCM data.
enum class AudioSource : int {
    None = 0,
    LocalFile,
    RadioStream,
};

// Front-end commands posted by the UI thread.
enum class AudioCommand : int {
    None = 0,
    Stop,
    PauseToggle,
    Next,
    Prev,
    PlayLocalIndex,     // payload = playlist index
    PlayRadioIndex,     // payload = station index
};

// Player transport state reported to the UI.
enum class AudioTransport : int {
    Stopped = 0,
    Playing,
    Paused,
    Connecting,
    BufferedEmpty,      // radio starved (will auto-reconnect)
};

// Immutable-ish view of the engine, copied by the UI every few frames.
struct AudioSnapshot {
    AudioTransport transport = AudioTransport::Stopped;
    AudioSource source = AudioSource::None;
    std::string nowPlaying;          // track filename or station+StreamTitle
    std::string stationName;
    int volumePercent = 70;          // 0..100
    int playlistCount = 0;
    int stationCount = 0;
    int currentTrackIndex = -1;
    int sampleRate = 0;
    std::array<float, 16> spectrum{}; // 0..1 per bar, pre-smoothed
};

class AudioEngine {
public:
    AudioEngine() = default;
    ~AudioEngine() = default;

    // Initialises ndsp (channel 0 music, channel 1 chime), synthesises the
    // Pomodoro chime and spawns the worker thread. `dspAvailable` is what
    // main() measured with ndspInit(); if false the engine stays dormant and
    // all methods degrade gracefully instead of crashing.
    bool start(bool dspAvailable, const Settings& settings,
               const MusicLibrary& music, const Stations& stations);
    void stop();                          // joins and frees threads/buffers

    // ---- UI-thread API ------------------------------------------------------
    void sendCommand(AudioCommand cmd, int payload = 0);
    void setVolumePercent(int percent);   // live master-volume update
    void setShuffle(bool shuffle);

    // Called from the Pomodoro tick; synthesised chime on channel 1.
    void playChime(bool countdownBlip);

    AudioSnapshot copy() const;
    bool dspAvailable() const { return dspAvailable_; }

    // ---- network-thread-only surface (called by libcurl callbacks) ---------
    // Kept public so the free-function callbacks in audio_engine.cpp can
    // reach them; they must never be touched from the UI thread.
    bool netAbortRequested() const { return quit_.load() || netAbort_.load(); }
    bool netIngest(u8* data, size_t len);
    void netSetIcyMetaInt(int value) { icyMetaInt_.store(value); hasIcyMeta_.store(true); }
    int  netIcyMetaInt() const { return icyMetaInt_.load(); }

    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;

private:
    // ---- worker plumbing ----------------------------------------------------
    static void audioThreadMain(void* self);
    static void networkThreadMain(void* self);
    void runAudioLoop();
    void runNetworkLoop();

    bool openLocalTrack(int index);
    bool openRadioStation(int index);
    void closeDecoder(bool releaseHandleOnly = false);
    bool decodeChunkToBuffer(int bufferIndex);   // false when starved/finished
    void pumpDecodedSpectrum(const s16* samples, size_t frameCount);
    bool ringInsertBlocking(const u8* data, size_t len);

    // ---- audio-thread-local mirror of the published view ---------------------
    struct Shared {
        std::string nowPlaying;
        std::string stationName;
        std::array<float, 16> spectrum{};
    } shared_;

    // ---- lock-free controls ---------------------------------------------------
    std::atomic<int> command_ { static_cast<int>(AudioCommand::None) };
    std::atomic<int> commandPayload_ { 0 };
    std::atomic<int> volumePercent_ { 70 };
    std::atomic<bool> shuffle_ { false };
    std::atomic<bool> quit_ { false };
    std::atomic<bool> netAbort_ { false };
    std::atomic<bool> netThreadLive_ { false };

    // The UI thread never writes to snapshot_; it reads a stable pointer.
    std::atomic<AudioSnapshot*> snapshot_ { nullptr };

    // ---- non-shared worker data ----------------------------------------------
    bool dspAvailable_ = false;
    bool paused_ = false;
    float volumeLevel_ = 0.70f;

    size_t rrIndex_ = 0;                  // round-robin cursor for shuffle
    std::string stationUrl_;              // audio thread writes, net thread copies
    std::atomic<int> localTrackIndex_ { -1 };
    std::atomic<int> netStationIndex_ { -1 };
    AudioSource activeSource_ = AudioSource::None;   // audio thread only

    // ICY metadata parsing state (network thread only).
    int    netStreamCounter_ = 0;
    int    netMetaRemaining_ = -1;        // -1: not collecting
    int    netMetaHave_ = 0;
    u8     netMetaWork_ [4352] {};
    size_t chimeBlipFrames_ = 0;
    bool   curlInited_ = false;
    bool   mpgInited_ = false;

    // libmpg123 decoder handle for local / feed mode.
    void* mpgHandle_ = nullptr;           // mpg123_handle*
    long decoderRate_ = 0;                // current rate reported to ndsp
    bool trackComplete_ = false;

    // ndsp wavebuf ring (three buffers with dedicated linear allocs).
    static constexpr int kWavBufCount = 3;
    static constexpr size_t kWavBufSamples = 8192;  // frames per buffer
    s16* pcmBuffers_[kWavBufCount] = { nullptr, nullptr, nullptr };
    ndspWaveBuf waveBufs_[kWavBufCount] {};

    // Pomodoro chime PCM (channel 1), generated at start().
    s16* chimeBuffer_ = nullptr;
    size_t chimeFrames_ = 0;
    ndspWaveBuf chimeWaveBuf_ {};
    bool chimeArmed_ = false;

    // Thread handles.
    Thread audioThread_ = nullptr;
    Thread netThread_ = nullptr;

    // Copies of the on-disk config, re-read at start().
    std::vector<std::string> tracks_;
    std::vector<RadioStation> stations_;
    std::string userAgent_;

    // Networking (network thread + decoder shared, see ring buffer below).
    static constexpr size_t kRingSize = 128 * 1024;   // Old-3DS friendly
    u8 ringBuf_[kRingSize] {};
    size_t ringReadPos_ = 0;
    size_t ringWritePos_ = 0;
    size_t ringUsed_ = 0;
    LightLock ringLock_ {};
    // Track the most recent in-band StreamTitle from the ICY metadata layer.
    std::atomic<bool> hasIcyMeta_ { false };
    std::atomic<int>  icyMetaInt_ { 0 };
    std::string icyStreamTitle_;
};

// Helper used by scenes/ui: converts a normalised energy sample into the
// visualizer's 0..1 band scale.
float spectrumBandScale(float rms);

} // namespace cozy
