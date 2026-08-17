#include "model/protocol.hpp"

#include "core/error.hpp"
#include "core/json.hpp"

#include <array>
#include <limits>

namespace filenest {
namespace {

std::int64_t RequireNonNegativeInteger(const json::Value::Object& object, const std::string_view key) {
    const auto value = json::Require(object, key).AsInteger();
    if (value < 0) {
        throw Error(ErrorCode::invalid_response, "JSON field '" + std::string(key) + "' must not be negative");
    }
    return value;
}

RemoteItem ParseItemValue(const json::Value& value) {
    const auto& object = value.AsObject();
    RemoteItem item;
    item.id = json::Require(object, "id").AsString();
    item.parent_id = json::Require(object, "parent_id").AsString();
    item.name = json::Require(object, "name").AsString();
    const auto& type = json::Require(object, "type").AsString();
    if (type == "file") {
        item.type = RemoteItemType::file;
    } else if (type == "folder") {
        item.type = RemoteItemType::folder;
    } else {
        throw Error(ErrorCode::invalid_response, "Remote item has unsupported type '" + type + "'");
    }
    item.size = static_cast<std::uint64_t>(RequireNonNegativeInteger(object, "size"));
    item.modified_at = json::Require(object, "modified_at").AsString();
    item.revision = json::Require(object, "revision").AsString();

    if (item.id.empty() || item.revision.empty()) {
        throw Error(ErrorCode::invalid_response, "Remote item ID and revision must not be empty");
    }
    if (item.type == RemoteItemType::folder && item.size != 0) {
        throw Error(ErrorCode::invalid_response, "Remote folder size must be zero");
    }
    static_cast<void>(ParseRfc3339Ticks(item.modified_at));

    if (const auto iterator = object.find("content_hash"); iterator != object.end() && !iterator->second.IsNull()) {
        item.content_hash = iterator->second.AsString();
    }
    return item;
}

int ParseDigits(const std::string_view text, const std::size_t offset, const std::size_t count) {
    if (offset + count > text.size()) {
        throw Error(ErrorCode::invalid_response, "Invalid RFC 3339 timestamp");
    }
    int value = 0;
    for (std::size_t index = offset; index < offset + count; ++index) {
        if (text[index] < '0' || text[index] > '9') {
            throw Error(ErrorCode::invalid_response, "Invalid RFC 3339 timestamp");
        }
        value = value * 10 + (text[index] - '0');
    }
    return value;
}

bool IsLeap(const int year) {
    return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

std::int64_t DaysFromCivil(int year, const unsigned month, const unsigned day) noexcept {
    year -= month <= 2U ? 1 : 0;
    const int era = (year >= 0 ? year : year - 399) / 400;
    const unsigned year_of_era = static_cast<unsigned>(year - era * 400);
    const unsigned adjusted_month = month > 2U ? month - 3U : month + 9U;
    const unsigned day_of_year = (153U * adjusted_month + 2U) / 5U + day - 1U;
    const unsigned day_of_era = year_of_era * 365U + year_of_era / 4U - year_of_era / 100U + day_of_year;
    return static_cast<std::int64_t>(era) * 146097 + static_cast<std::int64_t>(day_of_era) - 719468;
}

} // namespace

ServerInfo ParseServerInfo(const std::string_view input) {
    const auto document = json::Parse(input);
    const auto& object = document.AsObject();
    ServerInfo info;
    info.name = json::Require(object, "name").AsString();
    info.protocol_version = RequireNonNegativeInteger(object, "protocol_version");
    const auto& capabilities = json::Require(object, "capabilities").AsObject();
    info.capabilities.read = json::Require(capabilities, "read").AsBool();
    info.capabilities.write = json::Require(capabilities, "write").AsBool();
    info.capabilities.changes = json::Require(capabilities, "changes").AsBool();
    info.capabilities.range_requests = json::Require(capabilities, "range_requests").AsBool();
    return info;
}

RemoteItem ParseRemoteItem(const std::string_view input) {
    const auto document = json::Parse(input);
    return ParseItemValue(document);
}

std::vector<RemoteItem> ParseItemList(const std::string_view input) {
    const auto document = json::Parse(input);
    const auto& object = document.AsObject();
    const auto& values = json::Require(object, "items").AsArray();
    std::vector<RemoteItem> items;
    items.reserve(values.size());
    for (const auto& value : values) {
        items.push_back(ParseItemValue(value));
    }
    return items;
}

std::int64_t ParseRfc3339Ticks(const std::string_view timestamp) {
    if (timestamp.size() < 20 || timestamp[4] != '-' || timestamp[7] != '-' ||
        timestamp[10] != 'T' || timestamp[13] != ':' || timestamp[16] != ':') {
        throw Error(ErrorCode::invalid_response, "Invalid RFC 3339 timestamp '" + std::string(timestamp) + "'");
    }
    const int year = ParseDigits(timestamp, 0, 4);
    const int month = ParseDigits(timestamp, 5, 2);
    const int day = ParseDigits(timestamp, 8, 2);
    const int hour = ParseDigits(timestamp, 11, 2);
    const int minute = ParseDigits(timestamp, 14, 2);
    const int second = ParseDigits(timestamp, 17, 2);
    if (year < 1601 || month < 1 || month > 12 || day < 1 || hour > 23 || minute > 59 || second > 59) {
        throw Error(ErrorCode::invalid_response, "Out-of-range RFC 3339 timestamp '" + std::string(timestamp) + "'");
    }
    constexpr std::array<int, 12> days_per_month{31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int maximum_day = days_per_month[static_cast<std::size_t>(month - 1)];
    if (month == 2 && IsLeap(year)) {
        ++maximum_day;
    }
    if (day > maximum_day) {
        throw Error(ErrorCode::invalid_response, "Out-of-range RFC 3339 day '" + std::string(timestamp) + "'");
    }

    std::size_t position = 19;
    std::int64_t fractional_ticks = 0;
    if (position < timestamp.size() && timestamp[position] == '.') {
        ++position;
        const std::size_t fraction_start = position;
        int count = 0;
        while (position < timestamp.size() && timestamp[position] >= '0' && timestamp[position] <= '9') {
            if (count < 7) {
                fractional_ticks = fractional_ticks * 10 + (timestamp[position] - '0');
            }
            ++count;
            ++position;
        }
        if (position == fraction_start) {
            throw Error(ErrorCode::invalid_response, "Empty RFC 3339 fractional seconds");
        }
        while (count < 7) {
            fractional_ticks *= 10;
            ++count;
        }
    }
    if (position + 1 != timestamp.size() || timestamp[position] != 'Z') {
        throw Error(ErrorCode::invalid_response, "FileNest timestamps must use UTC 'Z'");
    }

    const auto days = DaysFromCivil(year, static_cast<unsigned>(month), static_cast<unsigned>(day));
    constexpr std::int64_t ticks_per_second = 10'000'000;
    const auto seconds = days * 86'400 + hour * 3'600 + minute * 60 + second;
    if (seconds > std::numeric_limits<std::int64_t>::max() / ticks_per_second) {
        throw Error(ErrorCode::invalid_response, "RFC 3339 timestamp is too large");
    }
    return seconds * ticks_per_second + fractional_ticks;
}

} // namespace filenest
