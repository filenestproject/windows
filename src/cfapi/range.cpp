#include "cfapi/range.hpp"

#include "core/error.hpp"

#include <algorithm>
#include <limits>

namespace filenest {

ByteRange AlignHydrationRange(const std::uint64_t required_offset,
                              const std::uint64_t required_length,
                              const std::uint64_t file_size) {
    constexpr std::uint64_t alignment = 4096;
    if (required_offset > file_size || (required_length == 0 && required_offset != file_size)) {
        throw Error(ErrorCode::invalid_response, "Invalid hydration range requested by CFAPI");
    }
    if (required_offset == file_size) {
        return {file_size, 0};
    }

    const auto available = file_size - required_offset;
    const auto requested = std::min(required_length, available);
    if (requested == 0) {
        throw Error(ErrorCode::invalid_response, "Empty hydration range requested before end of file");
    }
    const auto start = required_offset - required_offset % alignment;
    const auto unaligned_end = required_offset + requested;
    std::uint64_t end = unaligned_end;
    const auto remainder = end % alignment;
    if (remainder != 0 && end < file_size) {
        const auto increment = alignment - remainder;
        if (end > std::numeric_limits<std::uint64_t>::max() - increment) {
            end = file_size;
        } else {
            end = std::min(file_size, end + increment);
        }
    }
    return {start, end - start};
}

} // namespace filenest
