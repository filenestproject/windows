#pragma once

#include <mutex>
#include <string_view>

namespace filenest {

enum class LogLevel { debug, info, warning, error };

class Logger final {
public:
    static Logger& Instance();
    void Write(LogLevel level, std::string_view message);

private:
    std::mutex mutex_;
};

void Log(LogLevel level, std::string_view message);

} // namespace filenest
