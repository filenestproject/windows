#pragma once

#include "config/config.hpp"

#include <filesystem>

namespace filenest {

[[nodiscard]] std::filesystem::path ConfigFilePath();
[[nodiscard]] Config LoadConfigFile();
void SaveConfigFile(const Config& config);

} // namespace filenest
