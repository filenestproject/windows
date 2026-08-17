#include "config/config.hpp"

#include "client/url.hpp"
#include "core/error.hpp"

#include <algorithm>
#include <map>
#include <sstream>

namespace filenest {

Config ParseConfig(const std::string_view input) {
    std::map<std::string, std::string, std::less<>> values;
    std::istringstream stream{std::string(input)};
    std::string line;
    std::size_t line_number = 0;
    while (std::getline(stream, line)) {
        ++line_number;
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.empty() || line.starts_with('#')) {
            continue;
        }
        const auto separator = line.find('=');
        if (separator == std::string::npos || separator == 0 || separator + 1 == line.size()) {
            throw Error(ErrorCode::invalid_configuration,
                        "Invalid configuration entry on line " + std::to_string(line_number));
        }
        auto [iterator, inserted] = values.emplace(line.substr(0, separator), line.substr(separator + 1));
        if (!inserted) {
            throw Error(ErrorCode::invalid_configuration, "Duplicate configuration key '" + iterator->first + "'");
        }
    }
    const auto server = values.find("server_url");
    const auto root = values.find("sync_root");
    if (server == values.end() || root == values.end()) {
        throw Error(ErrorCode::invalid_configuration, "Configuration requires server_url and sync_root");
    }
    if (values.size() != 2) {
        throw Error(ErrorCode::invalid_configuration, "Configuration contains an unknown key");
    }
    std::u8string root_utf8;
    root_utf8.reserve(root->second.size());
    for (const unsigned char byte : root->second) {
        root_utf8.push_back(static_cast<char8_t>(byte));
    }
    Config config{server->second, std::filesystem::path(root_utf8)};
    ValidateConfig(config);
    return config;
}

std::string SerializeConfig(const Config& config) {
    ValidateConfig(config);
    const auto root = config.sync_root.u8string();
    return "# FileNest Windows client configuration (the bearer token is stored separately)\nserver_url=" +
           config.server_url + "\nsync_root=" + std::string(root.begin(), root.end()) + "\n";
}

void ValidateConfig(const Config& config) {
    static_cast<void>(ApiUrl(config.server_url));
    if (config.sync_root.empty() || !config.sync_root.is_absolute()) {
        throw Error(ErrorCode::invalid_configuration, "Sync root must be an absolute path");
    }
    const auto root = config.sync_root.u8string();
    if (std::find(root.begin(), root.end(), static_cast<char8_t>('\n')) != root.end() ||
        std::find(root.begin(), root.end(), static_cast<char8_t>('\r')) != root.end()) {
        throw Error(ErrorCode::invalid_configuration, "Sync root must not contain a line break");
    }
}

} // namespace filenest
