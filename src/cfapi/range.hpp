#pragma once

#include <cstdint>

namespace filenest {

struct ByteRange final {
    std::uint64_t offset = 0;
    std::uint64_t length = 0;
};

[[nodiscard]] ByteRange AlignHydrationRange(std::uint64_t required_offset,
                                             std::uint64_t required_length,
                                             std::uint64_t file_size);

} // namespace filenest
