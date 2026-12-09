// ============================================================================
//  CozyDock — logger.cpp
//  Thread-safe append-only file logger (sdmc:/3ds/CozyDock/error.log).
//  Author: MikePinku (pinkythegawd)  |  License: MIT
// ============================================================================
#include "logger.hpp"

#include <3ds.h>

#include <cstdarg>
#include <cstdio>
#include <ctime>

namespace cozy {

namespace {

FILE* g_logFile = nullptr;
LightLock g_logLock;

const char* severityTag(LogSeverity s) {
    switch (s) {
        case LogSeverity::Info:  return "INFO ";
        case LogSeverity::Warn:  return "WARN ";
        case LogSeverity::Error: return "ERROR";
    }
    return "LOG  ";
}

} // namespace

bool Logger::init(const std::string& path) {
    if (g_logFile) {
        // Re-init requested; keep the existing handle.
        return true;
    }
    LightLock_Init(&g_logLock);
    g_logFile = fopen(path.c_str(), "a");
    if (!g_logFile) {
        return false;
    }
    std::time_t now = std::time(nullptr);
    std::tm* tmv = std::localtime(&now);
    LightLock_Lock(&g_logLock);
    std::fprintf(g_logFile, "\n==== CozyDock session started %04d-%02d-%02d %02d:%02d:%02d ====\n",
                 tmv ? tmv->tm_year + 1900 : 0, tmv ? tmv->tm_mon + 1 : 0,
                 tmv ? tmv->tm_mday : 0, tmv ? tmv->tm_hour : 0,
                 tmv ? tmv->tm_min : 0, tmv ? tmv->tm_sec : 0);
    std::fflush(g_logFile);
    LightLock_Unlock(&g_logLock);
    return true;
}

void Logger::shutdown() {
    LightLock_Lock(&g_logLock);
    if (g_logFile) {
        std::fprintf(g_logFile, "==== CozyDock session ended ====\n");
        std::fclose(g_logFile);
        g_logFile = nullptr;
    }
    LightLock_Unlock(&g_logLock);
}

void Logger::writeLine(const char* level, const char* message) {
    std::time_t now = std::time(nullptr);
    std::tm* tmv = std::localtime(&now);
    LightLock_Lock(&g_logLock);
    if (g_logFile) {
        std::fprintf(g_logFile, "%04d-%02d-%02d %02d:%02d:%02d [%s] %s\n",
                     tmv ? tmv->tm_year + 1900 : 0, tmv ? tmv->tm_mon + 1 : 0,
                     tmv ? tmv->tm_mday : 0, tmv ? tmv->tm_hour : 0,
                     tmv ? tmv->tm_min : 0, tmv ? tmv->tm_sec : 0,
                     level, message);
        std::fflush(g_logFile);
    }
    LightLock_Unlock(&g_logLock);
}

void Logger::log(LogSeverity severity, const char* fmt, ...) {
    char buffer[512];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(buffer, sizeof(buffer), fmt, args);
    va_end(args);
    writeLine(severityTag(severity), buffer);
}

void Logger::info(const char* fmt, ...) {
    char buffer[512];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(buffer, sizeof(buffer), fmt, args);
    va_end(args);
    writeLine(severityTag(LogSeverity::Info), buffer);
}

void Logger::warn(const char* fmt, ...) {
    char buffer[512];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(buffer, sizeof(buffer), fmt, args);
    va_end(args);
    writeLine(severityTag(LogSeverity::Warn), buffer);
}

void Logger::error(const char* fmt, ...) {
    char buffer[512];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(buffer, sizeof(buffer), fmt, args);
    va_end(args);
    writeLine(severityTag(LogSeverity::Error), buffer);
}

} // namespace cozy
