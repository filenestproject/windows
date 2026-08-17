#pragma once

#include <string>
#include <string_view>

namespace filenest {

[[nodiscard]] bool IsSupportedWindowsFilename(std::string_view utf8_name, std::string* reason = nullptr);
void ValidateWindowsFilename(std::string_view utf8_name);

} // namespace filenest
