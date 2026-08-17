#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace filenest {

inline constexpr std::size_t kMaximumRemoteIdBytes = 2048;

[[nodiscard]] std::vector<std::byte> EncodePlaceholderIdentity(std::string_view remote_id);
[[nodiscard]] std::string DecodePlaceholderIdentity(std::span<const std::byte> identity);

} // namespace filenest
