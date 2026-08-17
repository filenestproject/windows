#include "client/winhttp_transport.hpp"

#include "core/error.hpp"
#include "core/windows_error.hpp"
#include "core/windows_utf.hpp"

#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <array>
#include <limits>
#include <optional>
#include <vector>

namespace filenest {
namespace {

class InternetHandle final {
public:
    explicit InternetHandle(HINTERNET value = nullptr) noexcept : value_(value) {}
    ~InternetHandle() { Reset(); }
    InternetHandle(const InternetHandle&) = delete;
    InternetHandle& operator=(const InternetHandle&) = delete;
    InternetHandle(InternetHandle&& other) noexcept : value_(other.value_) { other.value_ = nullptr; }
    InternetHandle& operator=(InternetHandle&& other) noexcept {
        if (this != &other) {
            Reset();
            value_ = other.value_;
            other.value_ = nullptr;
        }
        return *this;
    }
    [[nodiscard]] HINTERNET Get() const noexcept { return value_; }
    [[nodiscard]] explicit operator bool() const noexcept { return value_ != nullptr; }

private:
    void Reset() noexcept {
        if (value_ != nullptr) {
            WinHttpCloseHandle(value_);
            value_ = nullptr;
        }
    }
    HINTERNET value_;
};

[[noreturn]] void ThrowWinHttp(const std::string_view operation) {
    const DWORD code = GetLastError();
    throw Error(ErrorCode::server_unavailable,
                std::string(operation) + ": " + FormatWindowsError(code), static_cast<int>(code));
}

struct ParsedUrl final {
    std::wstring host;
    std::wstring path_and_query;
    INTERNET_PORT port = 0;
    bool secure = false;
};

ParsedUrl ParseUrl(const std::string_view utf8_url) {
    auto url = Utf8ToWide(utf8_url);
    URL_COMPONENTS components{};
    components.dwStructSize = sizeof(components);
    components.dwHostNameLength = static_cast<DWORD>(-1);
    components.dwUrlPathLength = static_cast<DWORD>(-1);
    components.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(url.c_str(), static_cast<DWORD>(url.size()), 0, &components)) {
        ThrowWinHttp("WinHttpCrackUrl failed");
    }
    ParsedUrl result;
    result.host.assign(components.lpszHostName, components.dwHostNameLength);
    result.path_and_query.assign(components.lpszUrlPath, components.dwUrlPathLength);
    if (components.dwExtraInfoLength != 0) {
        result.path_and_query.append(components.lpszExtraInfo, components.dwExtraInfoLength);
    }
    result.port = components.nPort;
    result.secure = components.nScheme == INTERNET_SCHEME_HTTPS;
    if (result.host.empty() || result.path_and_query.empty()) {
        throw Error(ErrorCode::invalid_configuration, "HTTP URL is missing a host or path");
    }
    return result;
}

void AddHeaders(const HINTERNET request, const HttpHeaders& headers) {
    for (const auto& [name, value] : headers) {
        if (name.empty() || name.find_first_of("\r\n:") != std::string::npos ||
            value.find_first_of("\r\n") != std::string::npos) {
            throw Error(ErrorCode::invalid_configuration, "Invalid HTTP request header");
        }
        const auto header = Utf8ToWide(name + ": " + value);
        if (!WinHttpAddRequestHeaders(request, header.c_str(), static_cast<DWORD>(header.size()),
                                      WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE)) {
            ThrowWinHttp("WinHttpAddRequestHeaders failed");
        }
    }
}

std::optional<std::string> QueryStringHeader(const HINTERNET request, const DWORD query) {
    DWORD size = 0;
    if (WinHttpQueryHeaders(request, query, WINHTTP_HEADER_NAME_BY_INDEX,
                            WINHTTP_NO_OUTPUT_BUFFER, &size, WINHTTP_NO_HEADER_INDEX)) {
        return std::string{};
    }
    const DWORD first_error = GetLastError();
    if (first_error == ERROR_WINHTTP_HEADER_NOT_FOUND) {
        return std::nullopt;
    }
    if (first_error != ERROR_INSUFFICIENT_BUFFER || size < sizeof(wchar_t)) {
        ThrowWinHttp("WinHttpQueryHeaders failed");
    }
    std::wstring buffer(size / sizeof(wchar_t), L'\0');
    if (!WinHttpQueryHeaders(request, query, WINHTTP_HEADER_NAME_BY_INDEX,
                             buffer.data(), &size, WINHTTP_NO_HEADER_INDEX)) {
        ThrowWinHttp("WinHttpQueryHeaders failed");
    }
    if (!buffer.empty() && buffer.back() == L'\0') {
        buffer.pop_back();
    }
    return WideToUtf8(buffer);
}

} // namespace


class WinHttpTransport::Impl final {
public:
    Impl() : session_(WinHttpOpen(L"FileNest-Windows/0.1", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                  WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)) {
        if (!session_) {
            ThrowWinHttp("WinHttpOpen failed");
        }
        if (!WinHttpSetTimeouts(session_.Get(), 10'000, 10'000, 30'000, 30'000)) {
            ThrowWinHttp("WinHttpSetTimeouts failed");
        }
    }

    HttpResponse Perform(const std::string_view url,
                         const HttpHeaders& headers,
                         const std::optional<std::span<const int>> accepted_statuses,
                         const ResponseValidator& validate_response,
                         const BodySink& sink,
                         const std::stop_token stop_token) {
        const auto parsed = ParseUrl(url);
        InternetHandle connection(WinHttpConnect(session_.Get(), parsed.host.c_str(), parsed.port, 0));
        if (!connection) {
            ThrowWinHttp("WinHttpConnect failed");
        }
        const DWORD flags = parsed.secure ? WINHTTP_FLAG_SECURE : 0;
        InternetHandle request(WinHttpOpenRequest(connection.Get(), L"GET", parsed.path_and_query.c_str(), nullptr,
                                                  WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags));
        if (!request) {
            ThrowWinHttp("WinHttpOpenRequest failed");
        }
        DWORD disabled_features = WINHTTP_DISABLE_REDIRECTS;
        if (!WinHttpSetOption(request.Get(), WINHTTP_OPTION_DISABLE_FEATURE,
                              &disabled_features, sizeof(disabled_features))) {
            ThrowWinHttp("WinHttpSetOption failed");
        }
        AddHeaders(request.Get(), headers);
        if (stop_token.stop_requested()) {
            throw Error(ErrorCode::cancelled, "HTTP request was cancelled");
        }
        if (!WinHttpSendRequest(request.Get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                                WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) {
            ThrowWinHttp("WinHttpSendRequest failed");
        }
        if (!WinHttpReceiveResponse(request.Get(), nullptr)) {
            ThrowWinHttp("WinHttpReceiveResponse failed");
        }

        DWORD status = 0;
        DWORD status_size = sizeof(status);
        if (!WinHttpQueryHeaders(request.Get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                 WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size, WINHTTP_NO_HEADER_INDEX)) {
            ThrowWinHttp("WinHttpQueryHeaders failed");
        }
        HttpResponse response;
        response.status = static_cast<int>(status);
        if (const auto content_range = QueryStringHeader(request.Get(), WINHTTP_QUERY_CONTENT_RANGE)) {
            response.headers.emplace("content-range", *content_range);
        }
        if (const auto content_length = QueryStringHeader(request.Get(), WINHTTP_QUERY_CONTENT_LENGTH)) {
            response.headers.emplace("content-length", *content_length);
        }
        const bool stream_to_sink = accepted_statuses.has_value() &&
                                    IsAcceptedStatus(response.status, *accepted_statuses);
        if (stream_to_sink && validate_response) {
            validate_response(response);
        }
        constexpr std::size_t maximum_metadata_body = 4U * 1024U * 1024U;
        constexpr std::size_t maximum_error_body = 64U * 1024U;
        const std::size_t body_limit = accepted_statuses.has_value() ? maximum_error_body : maximum_metadata_body;
        std::array<std::byte, 64U * 1024U> buffer{};

        while (true) {
            if (stop_token.stop_requested()) {
                throw Error(ErrorCode::cancelled, "HTTP request was cancelled");
            }
            DWORD available = 0;
            if (!WinHttpQueryDataAvailable(request.Get(), &available)) {
                ThrowWinHttp("WinHttpQueryDataAvailable failed");
            }
            if (available == 0) {
                break;
            }
            DWORD remaining = available;
            while (remaining != 0) {
                const DWORD requested = std::min<DWORD>(remaining, static_cast<DWORD>(buffer.size()));
                DWORD read = 0;
                if (!WinHttpReadData(request.Get(), buffer.data(), requested, &read)) {
                    ThrowWinHttp("WinHttpReadData failed");
                }
                if (read == 0) {
                    throw Error(ErrorCode::server_unavailable, "Server closed the HTTP response early");
                }
                const auto bytes = std::span(buffer).first(read);
                if (stream_to_sink) {
                    sink(bytes);
                } else {
                    if (bytes.size() > body_limit - response.body.size()) {
                        throw Error(ErrorCode::invalid_response, "HTTP response body exceeds the allowed size");
                    }
                    response.body.append(reinterpret_cast<const char*>(bytes.data()), bytes.size());
                }
                remaining -= read;
            }
        }
        return response;
    }

private:
    InternetHandle session_;
};

WinHttpTransport::WinHttpTransport() : impl_(std::make_unique<Impl>()) {}
WinHttpTransport::~WinHttpTransport() = default;

HttpResponse WinHttpTransport::Get(const std::string_view url, const HttpHeaders& headers) {
    return impl_->Perform(url, headers, std::nullopt, {}, {}, {});
}

HttpResponse WinHttpTransport::GetStreaming(const std::string_view url,
                                            const HttpHeaders& headers,
                                            const std::span<const int> accepted_statuses,
                                            const ResponseValidator& validate_response,
                                            const BodySink& sink,
                                            const std::stop_token stop_token) {
    return impl_->Perform(url, headers, accepted_statuses, validate_response, sink, stop_token);
}

} // namespace filenest
