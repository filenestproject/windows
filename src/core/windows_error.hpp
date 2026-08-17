#pragma once

#include "core/error.hpp"

#include <windows.h>

#include <string>
#include <string_view>

namespace filenest {

[[nodiscard]] std::string FormatWindowsError(DWORD code);
[[noreturn]] void ThrowHresult(ErrorCode category, HRESULT result, std::string_view operation);

} // namespace filenest
