#include "client/url.hpp"

#include "core/error.hpp"
#include "core/utf8.hpp"

#include <algorithm>
#include <cctype>

namespace filenest {
namespace {

bool IsUnreserved(const unsigned char value) {
    return std::isalnum(value) != 0 || value == '-' || value == '.' || value == '_' || value == '~';
}

} // namespace

ApiUrl::ApiUrl(std::string server_url) : server_url_(std::move(server_url)) {
    static_cast<void>(DecodeUtf8(server_url_));
    if (std::any_of(server_url_.begin(), server_url_.end(), [](const unsigned char character) {
            return character <= 0x20U || character == 0x7fU;
        })) {
        throw Error(ErrorCode::invalid_configuration, "Server URL must not contain whitespace or control characters");
    }
    const bool http = server_url_.starts_with("http://");
    const bool https = server_url_.starts_with("https://");
    if (!http && !https) {
        throw Error(ErrorCode::invalid_configuration, "Server URL must begin with http:// or https://");
    }
    const std::size_t authority_start = http ? 7 : 8;
    const auto path_start = server_url_.find('/', authority_start);
    const auto query_start = server_url_.find_first_of("?#", authority_start);
    const auto authority_end = std::min(path_start, query_start);
    if (authority_end == authority_start || server_url_.find('@', authority_start) < authority_end) {
        throw Error(ErrorCode::invalid_configuration, "Server URL must contain a host and no credentials");
    }
    if (query_start != std::string::npos ||
        (path_start != std::string::npos && path_start != server_url_.size() - 1)) {
        throw Error(ErrorCode::invalid_configuration,
                    "Server URL must be an origin without a path, query, or fragment");
    }
    if (server_url_.back() == '/') {
        server_url_.pop_back();
    }
}

const std::string& ApiUrl::server_url() const noexcept { return server_url_; }
std::string ApiUrl::ServerInfo() const { return server_url_ + "/api/v1/server"; }
std::string ApiUrl::ListChildren(const std::string_view parent_id) const {
    return server_url_ + "/api/v1/items?parent_id=" + PercentEncode(parent_id);
}
std::string ApiUrl::Item(const std::string_view id) const {
    return server_url_ + "/api/v1/items/" + PercentEncode(id);
}
std::string ApiUrl::Content(const std::string_view id) const { return Item(id) + "/content"; }

std::string ApiUrl::PercentEncode(const std::string_view value) {
    static constexpr char digits[] = "0123456789ABCDEF";
    std::string output;
    output.reserve(value.size());
    for (const unsigned char byte : value) {
        if (IsUnreserved(byte)) {
            output.push_back(static_cast<char>(byte));
        } else {
            output.push_back('%');
            output.push_back(digits[byte >> 4U]);
            output.push_back(digits[byte & 0x0fU]);
        }
    }
    return output;
}

} // namespace filenest
