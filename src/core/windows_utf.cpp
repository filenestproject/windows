#include "core/windows_utf.hpp"

#include "core/error.hpp"

#include <windows.h>

#include <limits>

namespace filenest {

std::wstring Utf8ToWide(const std::string_view value) {
    if (value.empty()) {
        return {};
    }
    if (value.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        throw Error(ErrorCode::invalid_response, "UTF-8 text is too large for Windows conversion");
    }
    const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                                           static_cast<int>(value.size()), nullptr, 0);
    if (length == 0) {
        throw Error(ErrorCode::invalid_response, "Invalid UTF-8 text", static_cast<int>(GetLastError()));
    }
    std::wstring result(static_cast<std::size_t>(length), L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()),
                            result.data(), length) != length) {
        throw Error(ErrorCode::invalid_response, "Failed to convert UTF-8 text", static_cast<int>(GetLastError()));
    }
    return result;
}

std::string WideToUtf8(const std::wstring_view value) {
    if (value.empty()) {
        return {};
    }
    if (value.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        throw Error(ErrorCode::invalid_response, "UTF-16 text is too large for Windows conversion");
    }
    const int length = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(),
                                           static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    if (length == 0) {
        throw Error(ErrorCode::invalid_response, "Invalid UTF-16 text", static_cast<int>(GetLastError()));
    }
    std::string result(static_cast<std::size_t>(length), '\0');
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()),
                            result.data(), length, nullptr, nullptr) != length) {
        throw Error(ErrorCode::invalid_response, "Failed to convert UTF-16 text", static_cast<int>(GetLastError()));
    }
    return result;
}

} // namespace filenest
