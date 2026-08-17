#pragma once

#include "model/remote_item.hpp"

#include <cstdint>
#include <string_view>
#include <vector>

namespace filenest {

[[nodiscard]] ServerInfo ParseServerInfo(std::string_view json);
[[nodiscard]] RemoteItem ParseRemoteItem(std::string_view json);
[[nodiscard]] std::vector<RemoteItem> ParseItemList(std::string_view json);

// Returns 100-nanosecond intervals since the Unix epoch.
[[nodiscard]] std::int64_t ParseRfc3339Ticks(std::string_view timestamp);

} // namespace filenest
