#include "core/utf8.hpp"

#include "core/error.hpp"

namespace filenest {
namespace {

[[noreturn]] void InvalidUtf8() {
    throw Error(ErrorCode::invalid_response, "Invalid UTF-8 text");
}

} // namespace

std::vector<std::uint32_t> DecodeUtf8(const std::string_view input) {
    std::vector<std::uint32_t> result;
    result.reserve(input.size());

    for (std::size_t index = 0; index < input.size();) {
        const auto lead = static_cast<unsigned char>(input[index]);
        std::uint32_t value = 0;
        std::size_t continuation_count = 0;

        if (lead <= 0x7fU) {
            value = lead;
        } else if ((lead & 0xe0U) == 0xc0U) {
            value = lead & 0x1fU;
            continuation_count = 1;
        } else if ((lead & 0xf0U) == 0xe0U) {
            value = lead & 0x0fU;
            continuation_count = 2;
        } else if ((lead & 0xf8U) == 0xf0U) {
            value = lead & 0x07U;
            continuation_count = 3;
        } else {
            InvalidUtf8();
        }

        if (index + continuation_count >= input.size()) {
            InvalidUtf8();
        }
        for (std::size_t offset = 1; offset <= continuation_count; ++offset) {
            const auto byte = static_cast<unsigned char>(input[index + offset]);
            if ((byte & 0xc0U) != 0x80U) {
                InvalidUtf8();
            }
            value = (value << 6U) | (byte & 0x3fU);
        }

        if ((continuation_count == 1 && value < 0x80U) ||
            (continuation_count == 2 && value < 0x800U) ||
            (continuation_count == 3 && value < 0x10000U) || value > 0x10ffffU ||
            (value >= 0xd800U && value <= 0xdfffU)) {
            InvalidUtf8();
        }

        result.push_back(value);
        index += continuation_count + 1;
    }
    return result;
}

std::string EncodeUtf8(const std::uint32_t code_point) {
    if (code_point <= 0x7fU) {
        return std::string(1, static_cast<char>(code_point));
    }
    if (code_point <= 0x7ffU) {
        return {static_cast<char>(0xc0U | (code_point >> 6U)),
                static_cast<char>(0x80U | (code_point & 0x3fU))};
    }
    if (code_point >= 0xd800U && code_point <= 0xdfffU) {
        InvalidUtf8();
    }
    if (code_point <= 0xffffU) {
        return {static_cast<char>(0xe0U | (code_point >> 12U)),
                static_cast<char>(0x80U | ((code_point >> 6U) & 0x3fU)),
                static_cast<char>(0x80U | (code_point & 0x3fU))};
    }
    if (code_point <= 0x10ffffU) {
        return {static_cast<char>(0xf0U | (code_point >> 18U)),
                static_cast<char>(0x80U | ((code_point >> 12U) & 0x3fU)),
                static_cast<char>(0x80U | ((code_point >> 6U) & 0x3fU)),
                static_cast<char>(0x80U | (code_point & 0x3fU))};
    }
    InvalidUtf8();
}

} // namespace filenest
