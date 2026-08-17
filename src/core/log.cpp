#include "core/log.hpp"

#include <chrono>
#include <ctime>
#include <iomanip>
#include <iostream>

namespace filenest {
namespace {

std::string_view LevelName(const LogLevel level) {
    switch (level) {
    case LogLevel::debug: return "DEBUG";
    case LogLevel::info: return "INFO";
    case LogLevel::warning: return "WARN";
    case LogLevel::error: return "ERROR";
    }
    return "UNKNOWN";
}

} // namespace

Logger& Logger::Instance() {
    static Logger logger;
    return logger;
}

void Logger::Write(const LogLevel level, const std::string_view message) {
    const auto now = std::chrono::system_clock::now();
    const auto value = std::chrono::system_clock::to_time_t(now);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &value);
#else
    localtime_r(&value, &local);
#endif
    const std::lock_guard lock(mutex_);
    std::cerr << std::put_time(&local, "%Y-%m-%d %H:%M:%S") << " [" << LevelName(level) << "] " << message << '\n';
}

void Log(const LogLevel level, const std::string_view message) {
    Logger::Instance().Write(level, message);
}

} // namespace filenest
