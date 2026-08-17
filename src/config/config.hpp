#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace filenest {

struct Config final {
    std::string server_url;
    std::filesystem::path sync_root;
};

[[nodiscard]] Config ParseConfig(std::string_view input);
[[nodiscard]] std::string SerializeConfig(const Config& config);
void ValidateConfig(const Config& config);

} // namespace filenest
