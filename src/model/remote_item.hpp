#pragma once

#include <cstdint>
#include <optional>
#include <string>

namespace filenest {

enum class RemoteItemType { file, folder };

struct RemoteItem final {
    std::string id;
    std::string parent_id;
    std::string name;
    RemoteItemType type = RemoteItemType::file;
    std::uint64_t size = 0;
    std::string modified_at;
    std::string revision;
    std::optional<std::string> content_hash;
};

struct ServerCapabilities final {
    bool read = false;
    bool write = false;
    bool changes = false;
    bool range_requests = false;
};

struct ServerInfo final {
    std::string name;
    std::int64_t protocol_version = 0;
    ServerCapabilities capabilities;
};

} // namespace filenest
