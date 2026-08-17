#include "client/filenest_client.hpp"

#include "core/error.hpp"
#include "model/protocol.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <limits>

namespace filenest {
namespace {

std::string SafeServerMessage(const HttpResponse& response) {
    // API error bodies are deliberately not echoed: they are untrusted server input and can be large.
    return "HTTP " + std::to_string(response.status);
}

std::uint64_t ParseUnsigned(const std::string_view value, const std::string_view field) {
    std::uint64_t output = 0;
    const auto result = std::from_chars(value.data(), value.data() + value.size(), output);
    if (value.empty() || result.ec != std::errc{} || result.ptr != value.data() + value.size()) {
        throw Error(ErrorCode::invalid_response, "Invalid " + std::string(field) + " response header");
    }
    return output;
}

void ValidateContentRange(const HttpResponse& response, const ByteRange expected) {
    const auto iterator = response.headers.find("content-range");
    if (iterator == response.headers.end() || !iterator->second.starts_with("bytes ")) {
        throw Error(ErrorCode::invalid_response, "HTTP 206 response is missing a valid Content-Range header");
    }
    const std::string_view value(iterator->second);
    const auto dash = value.find('-', 6);
    const auto slash = value.find('/', dash == std::string_view::npos ? 6 : dash + 1);
    if (dash == std::string_view::npos || slash == std::string_view::npos || slash + 1 >= value.size()) {
        throw Error(ErrorCode::invalid_response, "HTTP 206 response has an invalid Content-Range header");
    }
    const auto start = ParseUnsigned(value.substr(6, dash - 6), "Content-Range");
    const auto end = ParseUnsigned(value.substr(dash + 1, slash - dash - 1), "Content-Range");
    if (expected.length == 0 || expected.offset > std::numeric_limits<std::uint64_t>::max() - (expected.length - 1) ||
        start != expected.offset || end != expected.offset + expected.length - 1) {
        throw Error(ErrorCode::invalid_response, "Server returned a different byte range than requested");
    }
    const auto total = value.substr(slash + 1);
    if (total != "*" && ParseUnsigned(total, "Content-Range") <= end) {
        throw Error(ErrorCode::invalid_response, "Content-Range total does not include the returned bytes");
    }
}

} // namespace

FileNestClient::FileNestClient(std::unique_ptr<IHttpTransport> transport,
                               std::string server_url,
                               std::string bearer_token)
    : transport_(std::move(transport)), urls_(std::move(server_url)), bearer_token_(std::move(bearer_token)) {
    if (transport_ == nullptr) {
        throw Error(ErrorCode::invalid_configuration, "HTTP transport is required");
    }
    if (bearer_token_.empty() ||
        std::any_of(bearer_token_.begin(), bearer_token_.end(), [](const unsigned char character) {
            return character < 0x21U || character > 0x7eU;
        })) {
        throw Error(ErrorCode::invalid_configuration, "Bearer token must contain visible ASCII characters only");
    }
}

ServerInfo FileNestClient::GetServerInfo() {
    const auto response = GetAuthenticated(urls_.ServerInfo());
    auto info = ParseServerInfo(response.body);
    if (info.protocol_version != 1) {
        throw Error(ErrorCode::protocol_mismatch,
                    "Server protocol version " + std::to_string(info.protocol_version) + " is unsupported; expected 1");
    }
    if (!info.capabilities.read) {
        throw Error(ErrorCode::protocol_mismatch, "Server does not advertise the required read capability");
    }
    if (!info.capabilities.range_requests) {
        throw Error(ErrorCode::protocol_mismatch,
                    "Server does not advertise range requests, which CFAPI partial hydration requires");
    }
    return info;
}

std::vector<RemoteItem> FileNestClient::ListChildren(const std::string_view parent_id) {
    if (parent_id.empty()) {
        throw Error(ErrorCode::invalid_response, "Cannot list an empty remote parent ID");
    }
    const auto response = GetAuthenticated(urls_.ListChildren(parent_id));
    return ParseItemList(response.body);
}

RemoteItem FileNestClient::GetItem(const std::string_view id) {
    if (id.empty()) {
        throw Error(ErrorCode::invalid_response, "Cannot retrieve an empty remote item ID");
    }
    const auto response = GetAuthenticated(urls_.Item(id));
    return ParseRemoteItem(response.body);
}

void FileNestClient::DownloadContent(const std::string_view id,
                                     const ByteRange range,
                                     const BodySink& sink,
                                     const std::stop_token stop_token) {
    if (id.empty() || range.length == 0) {
        throw Error(ErrorCode::invalid_response, "Content download requires an item ID and non-empty range");
    }
    if (range.offset > std::numeric_limits<std::uint64_t>::max() - (range.length - 1)) {
        throw Error(ErrorCode::invalid_response, "Content range overflows 64 bits");
    }

    auto headers = AuthorizationHeaders();
    const auto last = range.offset + range.length - 1;
    headers.emplace_back("Range", "bytes=" + std::to_string(range.offset) + '-' + std::to_string(last));

    std::uint64_t received = 0;
    const BodySink bounded_sink = [&](const std::span<const std::byte> bytes) {
        if (stop_token.stop_requested()) {
            throw Error(ErrorCode::cancelled, "Content download was cancelled");
        }
        if (bytes.size() > range.length - received) {
            throw Error(ErrorCode::invalid_response, "Server sent more content bytes than requested");
        }
        sink(bytes);
        received += bytes.size();
    };
    constexpr std::array accepted_statuses{206};
    const auto response = transport_->GetStreaming(
        urls_.Content(id), headers, accepted_statuses,
        [&](const HttpResponse& head) { ValidateContentRange(head, range); }, bounded_sink, stop_token);
    if (response.status != 206) {
        ThrowForResponse(response, "download content");
    }
    if (received != range.length) {
        throw Error(ErrorCode::server_unavailable,
                    "Server closed a content response early (received " + std::to_string(received) + " of " +
                        std::to_string(range.length) + " bytes)");
    }
}

HttpHeaders FileNestClient::AuthorizationHeaders() const {
    return {{"Authorization", "Bearer " + bearer_token_}, {"Accept", "application/json"}};
}

HttpResponse FileNestClient::GetAuthenticated(const std::string_view url) {
    const auto response = transport_->Get(url, AuthorizationHeaders());
    if (response.status != 200) {
        ThrowForResponse(response, "retrieve metadata");
    }
    return response;
}

void FileNestClient::ThrowForResponse(const HttpResponse& response, const std::string_view operation) const {
    const auto detail = std::string(operation) + " failed: " + SafeServerMessage(response);
    if (response.status == 401) {
        throw Error(ErrorCode::authentication_failed, detail, response.status);
    }
    if (response.status == 404) {
        throw Error(ErrorCode::remote_item_missing, detail, response.status);
    }
    if (response.status == 0 || response.status >= 500) {
        throw Error(ErrorCode::server_unavailable, detail, response.status);
    }
    throw Error(ErrorCode::invalid_response, detail, response.status);
}

} // namespace filenest
