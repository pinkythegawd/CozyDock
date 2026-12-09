// ============================================================================
//  CozyDock — clock_pomodoro.cpp
//  RTC desk clock, Pomodoro FSM, and daily stats.json persistence.
//  Author: MikePinku (pinkythegawd)  |  License: MIT
// ============================================================================
#include "clock_pomodoro.hpp"

#include <3ds.h>
#include <3ds/services/ptmu.h>

#include <cstdio>
#include <ctime>

#include "logger.hpp"

namespace cozy {

namespace {
constexpr const char* kWeekdayNames[7] = {
    "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"
};
} // namespace

const char* pomodoroPhaseLabel(PomodoroPhase phase) {
    switch (phase) {
        case PomodoroPhase::Focus:       return "FOCUS";
        case PomodoroPhase::ShortBreak:  return "SHORT BREAK";
        case PomodoroPhase::LongBreak:   return "LONG BREAK";
        case PomodoroPhase::Idle:        return "IDLE";
        default:                         return "IDLE";
    }
}

// ---------------------------------------------------------------------------
// DeskClock
// ---------------------------------------------------------------------------
void DeskClock::update() {
    // NOTE: localtime() is used (not localtime_r) for maximal libc portability
    // across newlib/other newlib-likes; this runs on the UI thread only, so
    // the internal buffer is uncontended.
    const std::time_t rawNow = std::time(nullptr);
    std::tm* ptm = std::localtime(&rawNow);
    if (!ptm) {
        // Extremely defensive: never crash on a broken libc call.
        Logger::warn("localtime failed once; keeping previous clock values");
        return;
    }
    const std::tm localNow = *ptm;
    hour24_  = localNow.tm_hour;
    hour12_  = (hour24_ % 12 == 0) ? 12 : (hour24_ % 12);
    isPm_    = hour24_ >= 12;
    minute_  = localNow.tm_min;
    second_  = localNow.tm_sec;
    day_     = localNow.tm_mday;
    month_   = localNow.tm_mon + 1;
    year_    = localNow.tm_year + 1900;
    weekday_ = localNow.tm_wday;   // Sunday == 0, matches our name table

    // PTMU battery telemetry. 0x0..0xF mask report; we poll per frame —
    // both calls are cheap (~ microsecond rounds) and non-blocking.
    u8 batteryLevelByte = 0;
    if (R_SUCCEEDED(PTMU_GetBatteryLevel(&batteryLevelByte)) &&
        batteryLevelByte >= 1 && batteryLevelByte <= 5) {
        // libctru: level 0..5, map conservatively to a coarse percent.
        static const int levelPct[6] = { 0, 15, 40, 62, 82, 100 };
        batteryPercent_ = levelPct[batteryLevelByte];
    }

    u8 chargeState = 0;
    if (R_SUCCEEDED(PTMU_GetBatteryChargeState(&chargeState))) {
        charging_ = chargeState != 0;
    } else {
        charging_ = false;
    }
    acConnected_ = charging_;
}

const char* DeskClock::weekdayName() const {
    return ::cozy::kWeekdayNames
        [weekday_ >= 0 && weekday_ <= 6 ? weekday_ : 0];
}

// ---------------------------------------------------------------------------
// Pomodoro
// ---------------------------------------------------------------------------
void Pomodoro::configure(const Settings& settings) {
    settings_ = &settings;
    loadStats();
    if (phase_ == PomodoroPhase::Idle) {
        remainingSec_ = settings.focusMinutes * 60;
        phaseTotalSec_ = remainingSec_;
    }
}

void Pomodoro::loadStats() {
    completedToday_ = 0;
    totalFocusMinutes_ = 0;
    statsDate_.clear();

    FILE* f = std::fopen(kStatsPath, "rb");
    if (!f) {
        Logger::info("stats.json absent; starting fresh");
        return;
    }
    char buffer[512] {};
    const size_t n = std::fread(buffer, 1, sizeof(buffer) - 1, f);
    std::fclose(f);
    (void)n;

    // NOTE: jansson is used elsewhere; here we parse the tiny fixed schema
    // directly because stats.json is written by saveStats() itself and
    // keeping disk-free parsing of <=512 bytes avoids a heap roundtrip on
    // boot. Fields: {"date": "YYYYMMDD", "completedToday": N,
    // "totalFocusMinutes": M}
    char dateStr[16] {};
    int completed = 0, totalMin = 0;
    if (std::sscanf(buffer, "{\"date\": \"%15[0-9]\", \"completedToday\": %d, \"totalFocusMinutes\": %d}",
                    dateStr, &completed, &totalMin) == 3) {
        statsDate_ = dateStr;
        completedToday_ = completed > 0 ? completed : 0;
        totalFocusMinutes_ = totalMin > 0 ? totalMin : 0;
    }
    rollbackDateIfNeeded();
}

void Pomodoro::saveStats() const {
    char dateBuf[16] {};
    std::time_t now = std::time(nullptr);
    std::tm* tmv = std::localtime(&now);
    if (tmv) {
        std::snprintf(dateBuf, sizeof(dateBuf), "%04d%02d%02d",
                      tmv->tm_year + 1900, tmv->tm_mon + 1, tmv->tm_mday);
    }
    FILE* f = std::fopen(kStatsPath, "wb");
    if (!f) {
        Logger::error("cannot write %s", kStatsPath);
        return;
    }
    std::fprintf(f,
                 "{\"date\": \"%s\", \"completedToday\": %d, \"totalFocusMinutes\": %d}",
                 dateBuf, completedToday_, totalFocusMinutes_);
    std::fclose(f);
}

void Pomodoro::rollbackDateIfNeeded() {
    char dateBuf[16] {};
    std::time_t now = std::time(nullptr);
    std::tm* tmv = std::localtime(&now);
    std::snprintf(dateBuf, sizeof(dateBuf), "%04d%02d%02d",
                  tmv ? tmv->tm_year + 1900 : 0,
                  tmv ? tmv->tm_mon + 1 : 0,
                  tmv ? tmv->tm_mday : 0);
    if (statsDate_ != dateBuf) {
        // New day (or corrupt/foreign stats): reset counters, keep lifetime total.
        statsDate_ = dateBuf;
        completedToday_ = 0;
        dayStamp_ = std::atoi(dateBuf);
    } else {
        dayStamp_ = std::atoi(dateBuf);
    }
}

void Pomodoro::tick() {
    if (!settings_ || !running_ ||
        phase_ == PomodoroPhase::Idle) {
        return;
    }

    // Midnight rollover mid-session: keep the daily counter honest.
    char dateBuf[16] {};
    std::time_t now = std::time(nullptr);
    std::tm* tmv = std::localtime(&now);
    std::snprintf(dateBuf, sizeof(dateBuf), "%04d%02d%02d",
                  tmv ? tmv->tm_year + 1900 : 0,
                  tmv ? tmv->tm_mon + 1 : 0,
                  tmv ? tmv->tm_mday : 0);
    if (statsDate_ != dateBuf) {
        statsDate_ = dateBuf;
        completedToday_ = 0;
    }

    if (remainingSec_ > 0) {
        --remainingSec_;
    }

    // Soft countdown blips during the final seconds.
    pendingChime_.tick = (remainingSec_ <= 3 && remainingSec_ >= 1);

    if (remainingSec_ == 0) {
        // Session finished.
        if (phase_ == PomodoroPhase::Focus) {
            ++completedToday_;
            totalFocusMinutes_ += phaseTotalSec_ / 60;
            saveStats();
            ++completedThisSet_;
            if (completedThisSet_ >= settings_->pomodorosPerSet) {
                completedThisSet_ = 0;
                enterPhase(PomodoroPhase::LongBreak);
            } else {
                enterPhase(PomodoroPhase::ShortBreak);
            }
        } else {
            enterPhase(PomodoroPhase::Focus);
        }
        pendingChime_.play = true;
        running_ = phase_ != PomodoroPhase::Idle;
    }
}

ChimeRequest Pomodoro::takeChimeRequest() {
    ChimeRequest r = pendingChime_;
    pendingChime_ = ChimeRequest {};
    return r;
}

void Pomodoro::start() {
    if (phase_ != PomodoroPhase::Idle) {
        running_ = true;
        return;
    }
    completedThisSet_ = 0;
    enterPhase(PomodoroPhase::Focus);
    running_ = true;
}

void Pomodoro::pauseToggle() {
    if (phase_ == PomodoroPhase::Idle) return;
    running_ = !running_;
}

void Pomodoro::reset() {
    phase_ = PomodoroPhase::Idle;
    running_ = false;
    remainingSec_ = settings_ ? settings_->focusMinutes * 60 : 25 * 60;
    phaseTotalSec_ = remainingSec_;
    completedThisSet_ = 0;
}

void Pomodoro::skipPhase() {
    if (phase_ == PomodoroPhase::Idle) {
        start();
        return;
    }
    if (phase_ == PomodoroPhase::Focus) {
        // Skipping still counts the set progression but not as completed.
        if (completedThisSet_ + 1 >= settings_->pomodorosPerSet) {
            completedThisSet_ = 0;
            enterPhase(PomodoroPhase::LongBreak);
        } else {
            ++completedThisSet_;
            enterPhase(PomodoroPhase::ShortBreak);
        }
    } else {
        enterPhase(PomodoroPhase::Focus);
    }
    running_ = true;
}

void Pomodoro::applyPresets(int focusMin, int shortMin, int longMin) {
    // Durations live in Settings; the FSM reads them per-phase. Args are
    // informational here (UI already wrote them into Settings).
    (void)focusMin;
    (void)shortMin;
    (void)longMin;
    if (phase_ == PomodoroPhase::Idle) {
        if (settings_) {
            remainingSec_ = settings_->focusMinutes * 60;
            phaseTotalSec_ = remainingSec_;
        }
    }
}

void Pomodoro::resetDailyStats() {
    completedToday_ = 0;
    saveStats();
    Logger::info("daily pomodoro stats cleared");
}

void Pomodoro::enterPhase(PomodoroPhase next) {
    phase_ = next;
    int minutes = 25;
    if (settings_) {
        switch (next) {
            case PomodoroPhase::Focus:      minutes = settings_->focusMinutes; break;
            case PomodoroPhase::ShortBreak: minutes = settings_->shortBreakMinutes; break;
            case PomodoroPhase::LongBreak:  minutes = settings_->longBreakMinutes; break;
            default:                        minutes = settings_->focusMinutes; break;
        }
    }
    phaseTotalSec_ = minutes * 60;
    remainingSec_ = phaseTotalSec_;
    Logger::info("pomodoro entered %s for %d min",
                 pomodoroPhaseLabel(next), minutes);
}

float Pomodoro::progress() const {
    if (phaseTotalSec_ <= 0) return 0.f;
    const float consumed =
        static_cast<float>(phaseTotalSec_ - remainingSec_);
    return consumed / static_cast<float>(phaseTotalSec_);
}

} // namespace cozy
