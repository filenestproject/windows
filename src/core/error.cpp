#include "core/error.hpp"

namespace filenest {

Error::Error(const ErrorCode code, std::string message, const std::optional<int> native_code)
    : std::runtime_error(std::move(message)), code_(code), native_code_(native_code) {}

ErrorCode Error::code() const noexcept {
    return code_;
}

std::optional<int> Error::native_code() const noexcept {
    return native_code_;
}

std::string_view ErrorCodeName(const ErrorCode code) noexcept {
    switch (code) {
    case ErrorCode::invalid_configuration:
        return "invalid_configuration";
    case ErrorCode::server_unavailable:
        return "server_unavailable";
    case ErrorCode::authentication_failed:
        return "authentication_failed";
    case ErrorCode::protocol_mismatch:
        return "protocol_mismatch";
    case ErrorCode::remote_item_missing:
        return "remote_item_missing";
    case ErrorCode::filesystem_conflict:
        return "filesystem_conflict";
    case ErrorCode::unsupported_filename:
        return "unsupported_filename";
    case ErrorCode::cfapi_failure:
        return "cfapi_failure";
    case ErrorCode::invalid_response:
        return "invalid_response";
    case ErrorCode::cancelled:
        return "cancelled";
    }
    return "unknown";
}

} // namespace filenest
