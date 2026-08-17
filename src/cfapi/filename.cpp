#include "cfapi/filename.hpp"

#include "core/error.hpp"
#include "core/utf8.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <vector>

namespace filenest {
namespace {

bool Reject(std::string* reason, std::string message) {
    if (reason != nullptr) {
        *reason = std::move(message);
    }
    return false;
}

} // namespace

bool IsSupportedWindowsFilename(const std::string_view name, std::string* const reason) {
    if (name.empty() || name == "." || name == "..") {
        return Reject(reason, "name is empty or a dot path");
    }

    std::vector<std::uint32_t> code_points;
    try {
        code_points = DecodeUtf8(name);
    } catch (const Error&) {
        return Reject(reason, "name is not valid UTF-8");
    }

    std::size_t utf16_units = 0;
    for (const auto code_point : code_points) {
        utf16_units += code_point > 0xffffU ? 2U : 1U;
        if (code_point < 32U || code_point == '<' || code_point == '>' || code_point == ':' ||
            code_point == '"' || code_point == '/' || code_point == '\\' || code_point == '|' ||
            code_point == '?' || code_point == '*') {
            return Reject(reason, "name contains a character Windows does not permit");
        }
    }
    if (utf16_units > 255) {
        return Reject(reason, "name exceeds 255 UTF-16 code units");
    }
    if (name.back() == ' ' || name.back() == '.') {
        return Reject(reason, "name ends with a space or period");
    }

    std::string stem(name.substr(0, name.find('.')));
    std::transform(stem.begin(), stem.end(), stem.begin(), [](const unsigned char character) {
        return static_cast<char>(std::toupper(character));
    });
    static constexpr std::array<std::string_view, 4> fixed_reserved{"CON", "PRN", "AUX", "NUL"};
    if (std::find(fixed_reserved.begin(), fixed_reserved.end(), stem) != fixed_reserved.end()) {
        return Reject(reason, "name uses a reserved Windows device name");
    }
    if (stem.size() == 4 && (stem.starts_with("COM") || stem.starts_with("LPT")) &&
        stem[3] >= '1' && stem[3] <= '9') {
        return Reject(reason, "name uses a reserved Windows device name");
    }
    for (const std::string_view prefix : {"COM", "LPT"}) {
        if (stem == std::string(prefix) + "\xC2\xB9" || stem == std::string(prefix) + "\xC2\xB2" ||
            stem == std::string(prefix) + "\xC2\xB3") {
            return Reject(reason, "name uses a reserved Windows device name");
        }
    }
    return true;
}

void ValidateWindowsFilename(const std::string_view name) {
    std::string reason;
    if (!IsSupportedWindowsFilename(name, &reason)) {
        throw Error(ErrorCode::unsupported_filename,
                    "Remote name '" + std::string(name) + "' is unsupported on Windows: " + reason);
    }
}

} // namespace filenest
