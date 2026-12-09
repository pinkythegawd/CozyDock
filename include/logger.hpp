// ============================================================================
//  CozyDock — logger.hpp
//  Simple thread-safe file logger writing to sdmc:/3ds/CozyDock/error.log
//  Author: MikePinku (pinkythegawd)  |  License: MIT
// ============================================================================
#pragma once

#include <string>

namespace cozy {

// Severity levels, printed alongside timestamps in error.log.
enum class LogSeverity : int {
    Info = 0,
    Warn = 1,
    Error = 2,
};

// File logger used by every subsystem (audio, network, filesystem, UI).
// A single lightlock serializes writes so worker threads may log freely.
class Logger {
public:
    // Must be called once after sdmc is mountable (romfs/fsInit / pxless).
    // Returns false when the log file could not be created (logging disabled).
    static bool init(const std::string& path);
    static void shutdown();

    // Thread-safe formatted log line (printf-style).
    static void log(LogSeverity severity, const char* fmt, ...)
        __attribute__((format(printf, 2, 3)));

    // Convenience helpers.
    static void info(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
    static void warn(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
    static void error(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

private:
    Logger() = default;
    static void writeLine(const char* level, const char* message);
};

} // namespace cozy
