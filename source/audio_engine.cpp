// ============================================================================
//  CozyDock — audio_engine.cpp
//  Threaded ndsp + libmpg123 player with libcurl radio streaming.
//  Author: MikePinku (pinkythegawd)  |  License: MIT
// ============================================================================
#include "audio_engine.hpp"

#include <3ds.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <curl/curl.h>
#include <mpg123.h>

#include "logger.hpp"

namespace cozy {

namespace {

constexpr float kVolumeSoftMax = 0.92f;   // headroom for the DSP mixer
constexpr size_t kRingChunk = 8 * 1024;   // net->decoder hand-off block
constexpr double kPi = 3.14159265358979323846;

// Perceived-volume curve; sqrt keeps quiet levels usable.
float volumeCurve(int percent) {
    const float x = std::clamp(percent, 0, 100) / 100.0f;
    return kVolumeSoftMax * std::sqrt(x);
}

// ---- tiny radix-2 FFT for the 16-bar visualizer ---------------------------
constexpr int kFftSize = 512;

void fftRadix2(double* re, double* im, int n) {
    // Bit-reversal permutation.
    for (int i = 1, j = 0; i < n; ++i) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            std::swap(re[i], re[j]);
            std::swap(im[i], im[j]);
        }
    }
    // Butterfly stages.
    for (int len = 2; len <= n; len <<= 1) {
        const double ang = -2.0 * kPi / static_cast<double>(len);
        const double wRe = std::cos(ang), wIm = std::sin(ang);
        for (int i = 0; i < n; i += len) {
            double curRe = 1.0, curIm = 0.0;
            for (int k = 0; k < len / 2; ++k) {
                const double uRe = re[i + k],            uIm = im[i + k];
                const double vRe = re[i + k + len / 2] * curRe -
                                   im[i + k + len / 2] * curIm;
                const double vIm = re[i + k + len / 2] * curIm +
                                   im[i + k + len / 2] * curRe;
                re[i + k] = uRe + vRe;
                im[i + k] = uIm + vIm;
                re[i + k + len / 2] = uRe - vRe;
                im[i + k + len / 2] = uIm - vIm;
                const double nextRe = curRe * wRe - curIm * wIm;
                curIm = curRe * wIm + curIm * wRe;
                curRe = nextRe;
            }
        }
    }
}

// The Pomodoro chime is synthesised once at startup into a single buffer;
// the countdown "blip" simply plays the first frames of that buffer.
struct ChimeTone {
    double freq;
    double startSec;
    double durationSec;
    double amplitude;
};

void synthesizeChime(s16* buffer, size_t frames, size_t blipFrames,
                     int sampleRate) {
    static const ChimeTone notes[] = {
        { 523.25, 0.18, 0.44, 0.62 },   // C5
        { 659.25, 0.36, 0.44, 0.58 },   // E5
        { 783.99, 0.54, 0.62, 0.58 },   // G5
    };
    std::memset(buffer, 0, frames * 2 * sizeof(s16));

    // Countdown blip (1200 Hz, 140 ms, fast decay).
    for (size_t i = 0; i < blipFrames; ++i) {
        const double t = static_cast<double>(i) / sampleRate;
        const double env = std::exp(-t * 14.0);
        const double v = std::sin(2.0 * kPi * 1200.0 * t) * 0.55 * env;
        const s16 s = static_cast<s16>(std::lround(v * 32767.0 * 0.5));
        buffer[2 * i] = s;
        buffer[2 * i + 1] = s;
    }

    // Warm triad for the session-complete chime.
    for (const ChimeTone& nt : notes) {
        const size_t begin = static_cast<size_t>(nt.startSec * sampleRate);
        const size_t spanFrames =
            static_cast<size_t>(nt.durationSec * sampleRate);
        for (size_t i = 0; i < spanFrames; ++i) {
            const size_t idx = begin + i;
            if (idx >= frames) break;
            const double t = static_cast<double>(i) / sampleRate;
            const double attack = std::min(1.0, t / 0.012);
            const double env = std::exp(-t * 5.0) * attack * nt.amplitude;
            const double v =
                std::sin(2.0 * kPi * nt.freq * t) * env +
                0.18 * std::sin(2.0 * kPi * nt.freq * 2.0 * t) * env;
            const s16 s =
                static_cast<s16>(std::lround(v * 32767.0 * 0.45));
            const int mixedL = buffer[2 * idx] + s;
            const int mixedR = buffer[2 * idx + 1] + s;
            buffer[2 * idx] = static_cast<s16>(
                std::clamp(mixedL, -32768, 32767));
            buffer[2 * idx + 1] = static_cast<s16>(
                std::clamp(mixedR, -32768, 32767));
        }
    }
}

// Extract a StreamTitle from an ICY metadata block.
std::string extractStreamTitle(const u8* meta, size_t len) {
    std::string text(reinterpret_cast<const char*>(meta), len);
    const std::string key = "StreamTitle='";
    const size_t at = text.find(key);
    if (at == std::string::npos) return std::string();
    const size_t begin = at + key.size();
    const size_t end = text.find('\'', begin);
    if (end == std::string::npos) return std::string();
    return text.substr(begin, end - begin);
}

} // namespace

float spectrumBandScale(float rms) {
    // Compress raw magnitudes into a 0..1 display band.
    if (rms <= 0.0f) return 0.0f;
    const float v = std::sqrt(rms) * 1.35f;
    return std::clamp(v, 0.0f, 1.0f);
}

// ---------------------------------------------------------------------------
// Lifecycle
// ---------------------------------------------------------------------------
bool AudioEngine::start(bool dspAvailable, const Settings& settings,
                        const MusicLibrary& music, const Stations& stations) {
    dspAvailable_ = dspAvailable;
    volumePercent_.store(settings.volume);
    shuffle_.store(settings.shuffle);
    volumeLevel_ = volumeCurve(settings.volume);

    tracks_.assign(music.tracks().begin(), music.tracks().end());
    stations_.assign(stations.items().begin(), stations.items().end());
    userAgent_ = "CozyDock/1.0 (Nintendo 3DS; MikePinku)";

    LightLock_Init(&ringLock_);

    snapshot_.store(new AudioSnapshot());

    if (dspAvailable_) {
        // Channel 0: music. Channel 1: Pomodoro chime.
        ndspChnReset(0);
        ndspChnSetInterp(0, NDSP_INTERP_LINEAR);
        ndspChnSetRate(0, 44100.0f);
        ndspChnSetFormat(0, NDSP_FORMAT_STEREO_PCM16);
        ndspChnReset(1);
        ndspChnSetInterp(1, NDSP_INTERP_NONE);
        ndspChnSetRate(1, 44100.0f);
        ndspChnSetFormat(1, NDSP_FORMAT_STEREO_PCM16);
        float initialMix[12] {};
        initialMix[0] = initialMix[1] = volumeLevel_;
        ndspChnSetMix(0, initialMix);

        for (int i = 0; i < kWavBufCount; ++i) {
            pcmBuffers_[i] = static_cast<s16*>(
                linearAlloc(kWavBufSamples * 2 * sizeof(s16)));
            if (!pcmBuffers_[i]) {
                Logger::error("linearAlloc for wave buffer %d failed", i);
                dspAvailable_ = false;
                break;
            }
            std::memset(&waveBufs_[i], 0, sizeof(ndspWaveBuf));
            waveBufs_[i].data_vaddr = pcmBuffers_[i];
            waveBufs_[i].nsamples = kWavBufSamples;
            waveBufs_[i].status = NDSP_WBUF_FREE;
        }

        // Synthesise the Pomodoro chime (~1.6 s stereo, plus blip prefix).
        chimeBlipFrames_ = static_cast<size_t>(0.14 * 44100);
        chimeFrames_ = static_cast<size_t>(1.60 * 44100);
        chimeBuffer_ = static_cast<s16*>(
            linearAlloc(chimeFrames_ * 2 * sizeof(s16)));
        if (chimeBuffer_) {
            synthesizeChime(chimeBuffer_, chimeFrames_, chimeBlipFrames_, 44100);
            std::memset(&chimeWaveBuf_, 0, sizeof(ndspWaveBuf));
            chimeWaveBuf_.data_vaddr = chimeBuffer_;
            chimeWaveBuf_.status = NDSP_WBUF_FREE;
        } else {
            Logger::error("chime buffer allocation failed (Pomodoro alerts muted)");
        }
    } else {
        Logger::warn("DSP unavailable: CozyDock runs without audio output");
    }

    if (mpg123_init() == MPG123_OK) {
        mpgInited_ = true;
    } else {
        Logger::error("mpg123_init failed: decoding disabled this session");
    }

    if (curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK) {
        curlInited_ = true;
    } else {
        Logger::error("curl_global_init failed: radio streaming disabled");
    }

    audioThread_ = threadCreate(&AudioEngine::audioThreadMain, this,
                                0x8000, 0x3B, -2, -1);
    if (!audioThread_) {
        Logger::error("threadCreate(audio) failed");
        return true;   // still usable without audio
    }
    // threadCreate launches immediately; no explicit start call.
    Logger::info("audio engine started (dsp=%s, local=%d, radio=%d)",
                 dspAvailable_ ? "yes" : "no",
                 static_cast<int>(tracks_.size()),
                 static_cast<int>(stations_.size()));
    return true;
}

void AudioEngine::stop() {
    quit_.store(true);
    netAbort_.store(true);

    if (audioThread_) {
        threadJoin(audioThread_, 3'000'000'000ULL);
        threadFree(audioThread_);
        audioThread_ = nullptr;
    }
    if (netThread_) {
        threadJoin(netThread_, 5'000'000'000ULL);
        threadFree(netThread_);
        netThread_ = nullptr;
    }

    if (dspAvailable_) {
        ndspChnReset(0);
        ndspChnReset(1);
        for (int i = 0; i < kWavBufCount; ++i) {
            if (pcmBuffers_[i]) {
                linearFree(pcmBuffers_[i]);
                pcmBuffers_[i] = nullptr;
            }
        }
        if (chimeBuffer_) {
            linearFree(chimeBuffer_);
            chimeBuffer_ = nullptr;
        }
    }
    closeDecoder(true);

    AudioSnapshot* snap = snapshot_.exchange(nullptr);
    delete snap;

    if (mpgInited_) {
        mpg123_exit();
        mpgInited_ = false;
    }
    if (curlInited_) {
        curl_global_cleanup();
        curlInited_ = false;
    }
    Logger::info("audio engine stopped");
}

// ---------------------------------------------------------------------------
// Decoder lifecycle (audio thread)
// ---------------------------------------------------------------------------
void AudioEngine::closeDecoder(bool releaseHandleOnly) {
    if (mpgHandle_) {
        mpg123_close(static_cast<mpg123_handle*>(mpgHandle_));
        mpg123_delete(static_cast<mpg123_handle*>(mpgHandle_));
        mpgHandle_ = nullptr;
    }
    if (!releaseHandleOnly) {
        trackComplete_ = false;
        decoderRate_ = 0;
    }
}

bool AudioEngine::openLocalTrack(int index) {
    if (!dspAvailable_ || !mpgInited_) return false;
    if (tracks_.empty() || index < 0 ||
        index >= static_cast<int>(tracks_.size())) {
        return false;
    }

    closeDecoder();
    mpg123_handle* mh = mpg123_new(nullptr, nullptr);
    if (!mh) {
        Logger::error("mpg123_new failed");
        return false;
    }
    // Force plain 16-bit stereo output regardless of source encoding.
    if (mpg123_format(mh, 44100, MPG123_STEREO, MPG123_ENC_SIGNED_16) !=
        MPG123_OK) {
        Logger::error("mpg123_format negotiation failed for %s",
                      tracks_[index].c_str());
        mpg123_delete(mh);
        return false;
    }
    if (mpg123_param(mh, MPG123_RESYNC_LIMIT, 8192, 0.0) != MPG123_OK ||
        mpg123_param(mh, MPG123_FLAGS, MPG123_QUIET | MPG123_IGNORE_STREAMLENGTH, 0.0) != MPG123_OK) {
        Logger::warn("mpg123_param tweaks rejected; continuing with defaults");
    }
    if (mpg123_open(mh, tracks_[index].c_str()) != MPG123_OK) {
        Logger::error("mpg123_open failed: %s", tracks_[index].c_str());
        mpg123_delete(mh);
        return false;
    }

    mpgHandle_ = mh;
    localTrackIndex_.store(index);
    netStationIndex_.store(-1);
    stationUrl_.clear();
    netAbort_.store(true);   // park the network pump while local audio plays
    activeSource_ = AudioSource::LocalFile;
    decoderRate_ = 0;
    trackComplete_ = false;
    paused_ = false;

    // Snapshot promotion.
    AudioSnapshot* snap = snapshot_.load();
    if (snap) {
        snap->nowPlaying = trackDisplayName(tracks_[index]);
        snap->stationName.clear();
        snap->source = AudioSource::LocalFile;
        snap->transport = AudioTransport::Playing;
        snap->currentTrackIndex = index;
        snap->sampleRate = 44100;
        for (float& f : snap->spectrum) f = 0.0f;
    }
    Logger::info("playing local track %d: %s", index, tracks_[index].c_str());
    return true;
}

bool AudioEngine::openRadioStation(int index) {
    if (!dspAvailable_ || !mpgInited_ || !curlInited_) {
        Logger::warn("radio unavailable (dsp=%d curl=%d mpg=%d)",
                     dspAvailable_ ? 1 : 0, curlInited_ ? 1 : 0,
                     mpgInited_ ? 1 : 0);
        return false;
    }
    if (stations_.empty() || index < 0 ||
        index >= static_cast<int>(stations_.size())) {
        return false;
    }

    closeDecoder();
    mpg123_handle* mh = mpg123_new(nullptr, nullptr);
    if (!mh) {
        Logger::error("mpg123_new failed for radio");
        return false;
    }
    mpg123_format(mh, 44100, MPG123_STEREO, MPG123_ENC_SIGNED_16);
    mpg123_open_feed(mh);
    mpgHandle_ = mh;
    netStationIndex_.store(index);
    localTrackIndex_.store(-1);
    stationUrl_ = stations_[index].url;
    activeSource_ = AudioSource::RadioStream;
    decoderRate_ = 0;
    trackComplete_ = false;
    paused_ = false;

    // Reset the ring buffer for a fresh stream.
    LightLock_Lock(&ringLock_);
    ringReadPos_ = ringWritePos_ = ringUsed_ = 0;
    netStreamCounter_ = 0;
    netMetaRemaining_ = -1;
    netMetaHave_ = 0;
    hasIcyMeta_.store(false);
    icyMetaInt_.store(0);

    AudioSnapshot* snap = snapshot_.load();
    if (snap) {
        snap->nowPlaying = stations_[index].name;
        snap->stationName = stations_[index].name;
        snap->source = AudioSource::RadioStream;
        snap->transport = AudioTransport::Connecting;
        snap->currentTrackIndex = -1;
        snap->sampleRate = 0;
        for (float& f : snap->spectrum) f = 0.0f;
    }
    Logger::info("tuning radio %d: %s (%s)", index,
                 stations_[index].name.c_str(),
                 stations_[index].url.c_str());
    LightLock_Unlock(&ringLock_);

    netAbort_.store(false);
    if (!netThread_) {
        netThreadLive_.store(true);
        netThread_ = threadCreate(&AudioEngine::networkThreadMain, this,
                                  0x8000, 0x3C, -2, -1);
        if (!netThread_) {
            Logger::error("threadCreate(network) failed");
            netThreadLive_.store(false);
        } else {
            // threadCreate launches immediately; no explicit start call.
        }
    }
    return netThread_ != nullptr;
}

// ---------------------------------------------------------------------------
// Ring buffer (network thread writes, audio thread reads)
// ---------------------------------------------------------------------------
bool AudioEngine::ringInsertBlocking(const u8* data, size_t len) {
    // Locks internally; returns false only when a stop/abort was requested.
    for (size_t written = 0; written < len;) {
        if (quit_.load() || netAbort_.load()) return false;
        LightLock_Lock(&ringLock_);
        const size_t freeSpace = kRingSize - ringUsed_;
        const size_t take = std::min(len - written, freeSpace);
        for (size_t i = 0; i < take; ++i) {
            ringBuf_[ringWritePos_] = data[written + i];
            ringWritePos_ = (ringWritePos_ + 1) % kRingSize;
        }
        ringUsed_ += take;
        LightLock_Unlock(&ringLock_);
        written += take;
        if (written < len) {
            svcSleepThread(4'000'000ULL);   // 4 ms backpressure wait
        }
    }
    return true;
}

// ---------------------------------------------------------------------------
// Network thread
// ---------------------------------------------------------------------------
namespace {

struct NetCtx {
    AudioEngine* engine;
};

size_t writeCallback(char* ptr, size_t size, size_t nmemb, void* userdata) {
    NetCtx* ctx = static_cast<NetCtx*>(userdata);
    const size_t total = size * nmemb;
    if (total == 0) return 0;
    if (ctx->engine->netAbortRequested()) {
        return 0;   // aborts the transfer immediately
    }
    // ICY metadata stripping state machine lives in the engine.
    return ctx->engine->netIngest(reinterpret_cast<u8*>(ptr), total) ? total : 0;
}

size_t headerCallback(char* ptr, size_t size, size_t nmemb, void* userdata) {
    NetCtx* ctx = static_cast<NetCtx*>(userdata);
    const size_t len = size * nmemb;
    std::string line(ptr, std::min<size_t>(len, 256));
    std::transform(line.begin(), line.end(), line.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    const std::string key = "icy-metaint:";
    const size_t at = line.find(key);
    if (at != std::string::npos) {
        const int metaInt = std::atoi(line.c_str() + at + key.size());
        if (metaInt > 0 && metaInt <= 65536) {
            ctx->engine->netSetIcyMetaInt(metaInt);
            Logger::info("ICY metaint=%d", metaInt);
        }
    }
    return len;
}

} // namespace

bool AudioEngine::netIngest(u8* data, size_t len) {
    // Runs on the network thread. Strips ICY metadata blocks and forwards
    // pure MP3 frames into the ring buffer.
    const int spacing = netIcyMetaInt();
    if (spacing <= 0) {
        return ringInsertBlocking(data, len);
    }

    size_t offset = 0;
    while (offset < len) {
        if (quit_.load() || netAbort_.load()) return false;

        if (netMetaRemaining_ > 0) {
            // Collecting an ICY metadata block.
            const size_t take = std::min(static_cast<size_t>(netMetaRemaining_),
                                         len - offset);
            if (netMetaHave_ + static_cast<int>(take) <=
                static_cast<int>(sizeof(netMetaWork_))) {
                std::memcpy(netMetaWork_ + netMetaHave_, data + offset, take);
                netMetaHave_ += static_cast<int>(take);
            }
            netMetaRemaining_ -= static_cast<int>(take);
            offset += take;
            if (netMetaRemaining_ == 0) {
                const std::string title = extractStreamTitle(
                    netMetaWork_, static_cast<size_t>(netMetaHave_));
                if (!title.empty()) {
                    LightLock_Lock(&ringLock_);
                    icyStreamTitle_ = title;
                    AudioSnapshot* snap = snapshot_.load();
                    if (snap && netStationIndex_.load() >= 0) {
                        snap->nowPlaying = title;
                    }
                    LightLock_Unlock(&ringLock_);
                    Logger::info("StreamTitle: %s", title.c_str());
                }
                netMetaRemaining_ = -1;
                netMetaHave_ = 0;
                netStreamCounter_ = 0;
            }
            continue;
        }

        // Streaming audio payload up to the next metadata block.
        const size_t remaining = static_cast<size_t>(
            std::max(0, spacing - netStreamCounter_));
        const size_t take = std::min(remaining, len - offset);
        if (take > 0) {
            if (!ringInsertBlocking(data + offset, take)) return false;
            offset += take;
            netStreamCounter_ += static_cast<int>(take);
            continue;
        }

        if (offset < len) {
            // One length byte (n * 16 bytes of metadata follow).
            const int n = data[offset];
            ++offset;
            netMetaRemaining_ = n * 16;
            netMetaHave_ = 0;
            if (netMetaRemaining_ == 0) {
                netStreamCounter_ = 0;
            }
        }
    }
    return true;
}

void AudioEngine::networkThreadMain(void* self) {
    AudioEngine* eng = static_cast<AudioEngine*>(self);
    eng->runNetworkLoop();
}

void AudioEngine::runNetworkLoop() {
    NetCtx ctx { this };
    int consecutiveFailures = 0;

    while (!quit_.load() && netThreadLive_.load()) {
        if (netAbort_.load() || activeSource_ != AudioSource::RadioStream ||
            stationUrl_.empty()) {
            svcSleepThread(50'000'000ULL);   // idle: 50 ms
            continue;
        }

        CURL* eh = curl_easy_init();
        if (!eh) {
            Logger::error("curl_easy_init failed");
            svcSleepThread(2'000'000'000ULL);
            continue;
        }

        // NOTE: 3DS has no system CA bundle; most homebrew radios disable
        // strict peer verification. HTTPS still travels over mbedtls TLS.
        // Copy the URL so a concurrent source switch cannot invalidate it
        // mid-transfer.
        const std::string url = stationUrl_;
        curl_easy_setopt(eh, CURLOPT_URL, url.c_str());
        curl_easy_setopt(eh, CURLOPT_USERAGENT, userAgent_.c_str());
        curl_easy_setopt(eh, CURLOPT_WRITEFUNCTION, &writeCallback);
        curl_easy_setopt(eh, CURLOPT_WRITEDATA, &ctx);
        curl_easy_setopt(eh, CURLOPT_HEADERFUNCTION, &headerCallback);
        curl_easy_setopt(eh, CURLOPT_HEADERDATA, &ctx);
        curl_easy_setopt(eh, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(eh, CURLOPT_MAXREDIRS, 5L);
        curl_easy_setopt(eh, CURLOPT_CONNECTTIMEOUT, 12L);
        curl_easy_setopt(eh, CURLOPT_LOW_SPEED_LIMIT, 1L);
        curl_easy_setopt(eh, CURLOPT_LOW_SPEED_TIME, 25L);
        curl_easy_setopt(eh, CURLOPT_BUFFERSIZE, static_cast<long>(8 * 1024));
        curl_easy_setopt(eh, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(eh, CURLOPT_SSL_VERIFYHOST, 0L);
        curl_easy_setopt(eh, CURLOPT_NOSIGNAL, 1L);
        struct curl_slist* headers = nullptr;
        headers = curl_slist_append(headers, "Icy-MetaData: 1");
        headers = curl_slist_append(headers, "Connection: close");
        curl_easy_setopt(eh, CURLOPT_HTTPHEADER, headers);

        AudioSnapshot* snap = snapshot_.load();
        if (snap && activeSource_ == AudioSource::RadioStream) {
            snap->transport = AudioTransport::Connecting;
        }

        const CURLcode rc = curl_easy_perform(eh);
        curl_slist_free_all(headers);
        curl_easy_cleanup(eh);

        if (quit_.load() || netAbort_.load()) {
            continue;   // user-initiated change; loop re-arms lazily
        }
        if (rc != CURLE_OK) {
            ++consecutiveFailures;
            Logger::warn("radio transfer ended (%d): %s", rc,
                         curl_easy_strerror(rc));
        } else {
            consecutiveFailures = 0;
            Logger::info("radio stream closed cleanly; reconnecting");
        }
        if (consecutiveFailures > 0) {
            const int delayMs = std::min(1000 * (1 << consecutiveFailures), 15000);
            if (snap && activeSource_ == AudioSource::RadioStream) {
                snap->transport = AudioTransport::BufferedEmpty;
            }
            Logger::info("radio retry in %d ms", delayMs);
            svcSleepThread(static_cast<s64>(delayMs) * 1'000'000ULL);
        }
    }
}

// ---------------------------------------------------------------------------
// Audio thread
// ---------------------------------------------------------------------------
void AudioEngine::audioThreadMain(void* self) {
    AudioEngine* eng = static_cast<AudioEngine*>(self);
    eng->runAudioLoop();
}

void AudioEngine::runAudioLoop() {
    while (!quit_.load()) {
        // ---- command pump --------------------------------------------------
        const AudioCommand cmd =
            static_cast<AudioCommand>(command_.load());
        if (cmd != AudioCommand::None) {
            command_.store(static_cast<int>(AudioCommand::None));
            const int payload = commandPayload_.exchange(0);
            switch (cmd) {
                case AudioCommand::Stop:
                    closeDecoder();
                    netAbort_.store(true);
                    LightLock_Lock(&ringLock_);
                    ringReadPos_ = ringWritePos_ = ringUsed_ = 0;
                    LightLock_Unlock(&ringLock_);
                    activeSource_ = AudioSource::None;
                    paused_ = false;
                    if (AudioSnapshot* snap = snapshot_.load()) {
                        snap->transport = AudioTransport::Stopped;
                        snap->source = AudioSource::None;
                        for (float& f : snap->spectrum) f = 0.f;
                    }
                    break;
                case AudioCommand::PauseToggle:
                    paused_ = !paused_;
                    ndspChnSetPaused(0, paused_);
                    if (AudioSnapshot* snap = snapshot_.load()) {
                        snap->transport =
                            paused_ ? AudioTransport::Paused
                                    : AudioTransport::Playing;
                    }
                    break;
                case AudioCommand::Next:
                case AudioCommand::Prev: {
                    const bool prev = (cmd == AudioCommand::Prev);
                    if (activeSource_ == AudioSource::LocalFile &&
                        !tracks_.empty()) {
                        int idx = localTrackIndex_.load();
                        if (idx < 0) idx = 0;
                        const int last = static_cast<int>(tracks_.size()) - 1;
                        if (shuffle_.load()) {
                            rrIndex_ = (rrIndex_ + 3) % static_cast<size_t>(tracks_.size());
                            idx = static_cast<int>(rrIndex_);
                        } else {
                            idx = prev ? ((idx == 0) ? last : idx - 1)
                                       : ((idx == last) ? 0 : idx + 1);
                        }
                        if (!openLocalTrack(idx)) {
                            Logger::warn("skip target %d unavailable", idx);
                        }
                    } else if (activeSource_ == AudioSource::RadioStream &&
                               !stations_.empty()) {
                        int idx = netStationIndex_.load();
                        if (idx < 0) idx = 0;
                        const int last =
                            static_cast<int>(stations_.size()) - 1;
                        idx = prev ? ((idx == 0) ? last : idx - 1)
                                   : ((idx == last) ? 0 : idx + 1);
                        openRadioStation(idx);
                    } else if (activeSource_ == AudioSource::None) {
                        if (!tracks_.empty()) openLocalTrack(0);
                        else if (!stations_.empty()) openRadioStation(0);
                    }
                    break;
                }
                case AudioCommand::PlayLocalIndex:
                    openLocalTrack(payload);
                    break;
                case AudioCommand::PlayRadioIndex:
                    openRadioStation(payload);
                    break;
                case AudioCommand::None:
                    break;
            }
        }

        // ---- live volume ----------------------------------------------------
        if (dspAvailable_) {
            const float level = volumeCurve(volumePercent_.load());
            if (level != volumeLevel_) {
                volumeLevel_ = level;
                float mix[12] {};
                mix[0] = mix[1] = volumeLevel_;
                ndspChnSetMix(0, mix);
                // chime channel stays at full scale.
            }
        }

        // ---- idle handling ---------------------------------------------------
        if (!dspAvailable_ || activeSource_ == AudioSource::None) {
            svcSleepThread(50'000'000ULL);
            continue;
        }
        if (paused_) {
            svcSleepThread(30'000'000ULL);
            continue;
        }
        if (trackComplete_ && activeSource_ == AudioSource::LocalFile) {
            // Auto-advance to the next local track (respects shuffle).
            if (!tracks_.empty()) {
                int idx = localTrackIndex_.load();
                if (shuffle_.load()) {
                    rrIndex_ = (rrIndex_ + 3) % tracks_.size();
                    idx = static_cast<int>(rrIndex_);
                } else {
                    idx = (idx + 1) % static_cast<int>(tracks_.size());
                }
                openLocalTrack(idx);
            } else {
                closeDecoder();
                activeSource_ = AudioSource::None;
            }
            continue;
        }

        // ---- fetch a free wavebuf --------------------------------------------
        int freeIdx = -1;
        for (int i = 0; i < kWavBufCount; ++i) {
            if (waveBufs_[i].status == NDSP_WBUF_DONE ||
                waveBufs_[i].status == NDSP_WBUF_FREE) {
                waveBufs_[i].status = NDSP_WBUF_FREE;
                freeIdx = i;
                break;
            }
        }
        if (freeIdx < 0) {
            svcSleepThread(8'000'000ULL);
            continue;
        }

        if (decodeChunkToBuffer(freeIdx)) {
            waveBufs_[freeIdx].status = NDSP_WBUF_QUEUED;
            ndspChnWaveBufAdd(0, &waveBufs_[freeIdx]);
        }
    }
}

bool AudioEngine::decodeChunkToBuffer(int bufferIndex) {
    s16* dst = pcmBuffers_[bufferIndex];
    const size_t dstFrames = kWavBufSamples;
    size_t framesGot = 0;

    while (framesGot < dstFrames) {
        if (!mpgHandle_) {
            AudioSnapshot* snap = snapshot_.load();
            if (snap && activeSource_ == AudioSource::RadioStream) {
                snap->transport = AudioTransport::BufferedEmpty;
            }
            return false;
        }
        size_t done = 0;
        const int err = mpg123_read(
            static_cast<mpg123_handle*>(mpgHandle_),
            reinterpret_cast<unsigned char*>(dst + framesGot * 2),
            (dstFrames - framesGot) * 2 * sizeof(s16), &done);

        if (err == MPG123_NEW_FORMAT) {
            long rate = 0;
            int channels = 0, encoding = 0;
            if (mpg123_getformat(static_cast<mpg123_handle*>(mpgHandle_),
                                 &rate, &channels, &encoding) == MPG123_OK) {
                if (rate > 0) {
                    ndspChnSetRate(0, static_cast<float>(rate));
                    decoderRate_ = rate;
                    if (AudioSnapshot* snap = snapshot_.load()) {
                        snap->sampleRate = rate;
                    }
                    Logger::info("stream format: %ld Hz, %d ch", rate, channels);
                }
            }
            continue;   // mpg123 wants another read call
        }
        if (err == MPG123_DONE) {
            trackComplete_ = true;
            break;
        }
        if (err == MPG123_NEED_MORE) {
            // Only feed-mode (radio) decoding ever needs more input.
            if (activeSource_ != AudioSource::RadioStream) {
                Logger::warn("file decoder starved unexpectedly");
                break;
            }
            u8 chunk[kRingChunk] {};
            size_t pulled = 0;
            LightLock_Lock(&ringLock_);
            const size_t available = std::min(ringUsed_, kRingChunk);
            for (size_t i = 0; i < available; ++i) {
                chunk[i] = ringBuf_[ringReadPos_];
                ringReadPos_ = (ringReadPos_ + 1) % kRingSize;
            }
            ringUsed_ -= available;
            pulled = available;
            LightLock_Unlock(&ringLock_);
            if (pulled > 0) {
                mpg123_feed(static_cast<mpg123_handle*>(mpgHandle_), chunk,
                            pulled);
                continue;
            }
            // Ring starved this iteration; hand back partial audio if any.
            if (framesGot == 0) {
                if (AudioSnapshot* snap = snapshot_.load()) {
                    snap->transport = AudioTransport::BufferedEmpty;
                }
                return false;
            }
            break;
        }
        if (err != MPG123_OK) {
            // Robust resync instead of killing playback.
            Logger::warn("mpg123_read error %d; resyncing", err);
            break;
        }
        framesGot += done / (2 * sizeof(s16));
    }

    if (framesGot == 0) return false;

    waveBufs_[bufferIndex].nsamples = static_cast<u32>(framesGot);
    pumpDecodedSpectrum(dst, framesGot);
    if (AudioSnapshot* snap = snapshot_.load()) {
        snap->transport = AudioTransport::Playing;
        snap->source = activeSource_;
        if (decoderRate_ > 0) snap->sampleRate = decoderRate_;
    }
    return true;
}

void AudioEngine::pumpDecodedSpectrum(const s16* samples, size_t frameCount) {
    if (frameCount == 0) return;
    // Downmix to mono and retain the freshest kFftSize samples.
    static double window[kFftSize];
    static size_t fill = 0;
    static std::array<float, 16> bandEnergy {};

    size_t consumed = 0;
    while (consumed < frameCount) {
        const size_t take = std::min<size_t>(frameCount - consumed,
                                             kFftSize - fill);
        for (size_t i = 0; i < take; ++i) {
            const s16 l = samples[(consumed + i) * 2];
            const s16 r = samples[(consumed + i) * 2 + 1];
            window[fill + i] =
                (static_cast<double>(l) + static_cast<double>(r)) / 2.0
                / 32768.0;
        }
        fill += take;
        consumed += take;

        if (fill == kFftSize) {
            // Hanning window + FFT.
            double re[kFftSize], im[kFftSize];
            for (int i = 0; i < kFftSize; ++i) {
                const double w =
                    0.5 * (1.0 - std::cos(2.0 * kPi * i / (kFftSize - 1)));
                re[i] = window[i] * w;
                im[i] = 0.0;
            }
            fftRadix2(re, im, kFftSize);

            // Log-ish 16-band mapping between 60 Hz and 12 kHz.
            const double sampleRate =
                decoderRate_ > 0 ? decoderRate_ : 44100.0;
            double bandMax[16] {};
            for (int k = 1; k < kFftSize / 2; ++k) {
                const double freq =
                    sampleRate * k / static_cast<double>(kFftSize);
                if (freq < 60.0 || freq > 12000.0) continue;
                const double norm =
                    std::log(freq / 60.0) / std::log(12000.0 / 60.0);
                int band = static_cast<int>(norm * 16.0);
                band = std::clamp(band, 0, 15);
                const double mag = std::sqrt(re[k] * re[k] + im[k] * im[k]);
                if (mag > bandMax[band]) bandMax[band] = mag;
            }
            for (int b = 0; b < 16; ++b) {
                const float target = spectrumBandScale(
                    static_cast<float>(bandMax[b] * 0.9));
                const float prev = bandEnergy[b];
                // Fast attack, slow decay -> lively but stable bars.
                bandEnergy[b] = target > prev
                                    ? prev + (target - prev) * 0.65f
                                    : prev * 0.82f;
            }
            fill = 0;

            // Publish into the shared view.
            for (int b = 0; b < 16; ++b) {
                shared_.spectrum[b] = bandEnergy[b];
            }
        }
    }
    if (AudioSnapshot* snap = snapshot_.load()) {
        snap->spectrum = shared_.spectrum;
    }
}

// ---------------------------------------------------------------------------
// UI-thread surface
// ---------------------------------------------------------------------------
void AudioEngine::sendCommand(AudioCommand cmd, int payload) {
    commandPayload_.store(payload);
    command_.store(static_cast<int>(cmd));
}

void AudioEngine::setVolumePercent(int percent) {
    // The audio thread applies the mixer level at frame cadence.
    volumePercent_.store(std::clamp(percent, 0, 100));
}

void AudioEngine::setShuffle(bool shuffle) { shuffle_.store(shuffle); }

void AudioEngine::playChime(bool countdownBlip) {
    if (!dspAvailable_ || !chimeBuffer_) return;
    const size_t frames = countdownBlip
                              ? chimeBlipFrames_
                              : chimeFrames_;
    if (chimeArmed_ &&
        chimeWaveBuf_.status != NDSP_WBUF_DONE &&
        chimeWaveBuf_.status != NDSP_WBUF_FREE) {
        return;   // previous chime still ringing; don't stack
    }
    chimeArmed_ = true;
    chimeWaveBuf_.nsamples = static_cast<u32>(frames);
    chimeWaveBuf_.status = NDSP_WBUF_FREE;
    ndspChnWaveBufAdd(1, &chimeWaveBuf_);
}

AudioSnapshot AudioEngine::copy() const {
    AudioSnapshot out;
    if (const AudioSnapshot* snap = snapshot_.load()) {
        out = *snap;
    }
    out.volumePercent = volumePercent_.load();
    out.playlistCount = static_cast<int>(tracks_.size());
    out.stationCount = static_cast<int>(stations_.size());
    return out;
}

} // namespace cozy
