#pragma once

#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace filenest {

enum class ErrorCode {
    invalid_configuration,
    server_unavailable,
    authentication_failed,
    protocol_mismatch,
    remote_item_missing,
    filesystem_conflict,
    unsupported_filename,
    cfapi_failure,
    invalid_response,
    cancelled,
};

class Error final : public std::runtime_error {
public:
    Error(ErrorCode code, std::string message, std::optional<int> native_code = std::nullopt);

    [[nodiscard]] ErrorCode code() const noexcept;
    [[nodiscard]] std::optional<int> native_code() const noexcept;

private:
    ErrorCode code_;
    std::optional<int> native_code_;
};

[[nodiscard]] std::string_view ErrorCodeName(ErrorCode code) noexcept;

} // namespace filenest
