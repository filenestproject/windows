#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace filenest {

[[nodiscard]] std::vector<std::uint32_t> DecodeUtf8(std::string_view input);
[[nodiscard]] std::string EncodeUtf8(std::uint32_t code_point);

} // namespace filenest
