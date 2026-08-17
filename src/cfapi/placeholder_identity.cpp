#include "cfapi/placeholder_identity.hpp"

#include "core/error.hpp"
#include "core/utf8.hpp"

#include <algorithm>
#include <array>

namespace filenest {
namespace {

constexpr std::array<std::byte, 4> magic{std::byte{'F'}, std::byte{'N'}, std::byte{'I'}, std::byte{'D'}};
constexpr std::byte version{1};
constexpr std::size_t header_size = 8;

} // namespace

std::vector<std::byte> EncodePlaceholderIdentity(const std::string_view remote_id) {
    if (remote_id.empty() || remote_id.size() > kMaximumRemoteIdBytes || remote_id.find('\0') != std::string_view::npos) {
        throw Error(ErrorCode::invalid_response, "Remote item ID has an unsupported length or contains NUL");
    }
    static_cast<void>(DecodeUtf8(remote_id));

    std::vector<std::byte> result(header_size + remote_id.size());
    std::copy(magic.begin(), magic.end(), result.begin());
    result[4] = version;
    result[5] = std::byte{0};
    result[6] = static_cast<std::byte>((remote_id.size() >> 8U) & 0xffU);
    result[7] = static_cast<std::byte>(remote_id.size() & 0xffU);
    for (std::size_t index = 0; index < remote_id.size(); ++index) {
        result[header_size + index] = static_cast<std::byte>(static_cast<unsigned char>(remote_id[index]));
    }
    return result;
}

std::string DecodePlaceholderIdentity(const std::span<const std::byte> identity) {
    if (identity.size() < header_size || !std::equal(magic.begin(), magic.end(), identity.begin()) ||
        identity[4] != version || identity[5] != std::byte{0}) {
        throw Error(ErrorCode::invalid_response, "Malformed or unsupported FileNest placeholder identity");
    }
    const auto length = (std::to_integer<std::size_t>(identity[6]) << 8U) |
                        std::to_integer<std::size_t>(identity[7]);
    if (length == 0 || length > kMaximumRemoteIdBytes || identity.size() != header_size + length) {
        throw Error(ErrorCode::invalid_response, "Invalid FileNest placeholder identity length");
    }
    std::string remote_id(length, '\0');
    for (std::size_t index = 0; index < length; ++index) {
        remote_id[index] = static_cast<char>(std::to_integer<unsigned char>(identity[header_size + index]));
    }
    if (remote_id.find('\0') != std::string::npos) {
        throw Error(ErrorCode::invalid_response, "FileNest placeholder identity contains NUL");
    }
    static_cast<void>(DecodeUtf8(remote_id));
    return remote_id;
}

} // namespace filenest
