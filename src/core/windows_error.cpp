#include "core/windows_error.hpp"

#include "core/windows_utf.hpp"

#include <sstream>

namespace filenest {

std::string FormatWindowsError(const DWORD code) {
    wchar_t* buffer = nullptr;
    const DWORD length = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                                            FORMAT_MESSAGE_IGNORE_INSERTS,
                                        nullptr, code, 0, reinterpret_cast<wchar_t*>(&buffer), 0, nullptr);
    if (length == 0 || buffer == nullptr) {
        return "Windows error " + std::to_string(code);
    }
    std::wstring message(buffer, length);
    LocalFree(buffer);
    while (!message.empty() && (message.back() == L'\r' || message.back() == L'\n' || message.back() == L' ')) {
        message.pop_back();
    }
    return WideToUtf8(message) + " (" + std::to_string(code) + ')';
}

void ThrowHresult(const ErrorCode category, const HRESULT result, const std::string_view operation) {
    const DWORD code = HRESULT_FACILITY(result) == FACILITY_WIN32 ? HRESULT_CODE(result) : static_cast<DWORD>(result);
    throw Error(category, std::string(operation) + ": " + FormatWindowsError(code), static_cast<int>(result));
}

} // namespace filenest
