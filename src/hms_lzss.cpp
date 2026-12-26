#include "hms_lzss.hpp"

#include <algorithm>
#include <cstddef>
#include <stdexcept>

namespace boarder {

void unpack_hms_group(std::span<const std::uint8_t> stored, std::span<std::uint8_t> output) {
    if (stored.size() < 4) throw std::runtime_error("Truncated HMS LZSS header");
    const auto size = stored[0] | (stored[1] << 8) | (stored[2] << 16) | (std::uint32_t(stored[3]) << 24);
    if (size != output.size()) throw std::runtime_error("Inconsistent HMS LZSS length");

    // 0x10001e10: a zero-filled 4 KiB ring, initially writing at 0xfee.
    // The last 4096 bytes of output already hold the live history.
    constexpr std::size_t window = 4096, initial = 0xfee;
    std::size_t pos = 4, written = 0;
    const auto take = [&] {
        if (pos == stored.size()) throw std::runtime_error("Truncated HMS LZSS token stream");
        return stored[pos++];
    };
    while (written < output.size()) {
        const auto flags = take();
        for (unsigned bit = 1; bit <= 0x80 && written < output.size(); bit <<= 1) {
            if (flags & bit) {
                output[written++] = take();
                continue;
            }
            const auto low = take();
            const auto packed = take();
            const std::size_t slot = low | ((packed & 0xf0u) << 4);
            const std::size_t length = (packed & 0x0fu) + 3;
            const auto cursor = (initial + written) % window;
            const auto distance = cursor > slot ? cursor - slot : cursor + window - slot;

            // 0x10001e78: copy forward, including bytes just emitted, and
            // stop at the decoded length even inside the final reference.
            const auto count = std::min(length, output.size() - written);
            for (std::size_t i = 0; i < count; ++i) {
                output[written] = written < distance ? 0 : output[written - distance];
                ++written;
            }
        }
    }
    if (pos != stored.size()) throw std::runtime_error("Trailing HMS LZSS data");
}

} // namespace boarder
