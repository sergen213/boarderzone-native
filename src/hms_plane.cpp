#include "hms_plane.hpp"

#include <cstddef>
#include <cstring>
#include <stdexcept>

namespace boarder {
void apply_hms_group(std::span<std::uint8_t> next, std::span<const std::uint8_t> previous,
                     unsigned width, unsigned mode, std::span<const std::uint8_t> mask,
                     std::span<const std::uint8_t> unpacked) {
    if (!width || width % 8 || next.empty() || next.size() % width || next.size() != previous.size())
        throw std::runtime_error("Invalid HMS plane dimensions");
    const auto height = static_cast<std::int64_t>(next.size() / width);
    if (height % 8 || mask.size() != (next.size() / 64 + 7) / 8)
        throw std::runtime_error("Invalid HMS block grid");
    const auto block_bytes = hms_bytes_per_block(mode);
    if (!block_bytes) throw std::runtime_error("Unsupported HMS block mode");

    // hmsDecod!VP_MB88_handler (0x100024ca) advances eight pixels per tile,
    // then seven more scanlines. mbBuildBlockList (0x10002319) consumes one
    // continuous MSB-first mask, with no padding between rows of tiles.
    std::size_t block = 0;
    for (std::int64_t y = 0; y < height; y += 8) {
        for (std::int64_t x = 0; x < width; x += 8, ++block) {
            if (!(mask[block / 8] & (0x80u >> (block % 8)))) continue;

            if (unpacked.size() < block_bytes) throw std::runtime_error("Truncated HMS block data");
            auto* dest = next.data() + y * width + x;
            if (mode == hms_mono) {
                // decode_MB_MONO (0x10001f90) expands one component over the tile.
                if (unpacked[0] > 63) throw std::runtime_error("Invalid HMS mono sample");
                for (std::int64_t row = 0; row < 8; ++row)
                    std::memset(dest + row * width, unpacked[0], 8);
            } else if (mode == hms_delta) {
                // decode_MB_6BD (0x10001ef0) adds one byte per sample modulo 64.
                for (std::int64_t row = 0; row < 8; ++row)
                    for (unsigned col = 0; col < 8; ++col) {
                        auto& sample = dest[row * width + col];
                        sample = (sample + unpacked[row * 8 + col]) & 0x3f;
                    }
            } else {
                // decode_MB_R6B's x87 exchanges at 0x100022b8 put the eight
                // literal rows back in input order, with no value conversion.
                const auto* source = unpacked.data();
                std::int64_t stride = 8;
                if (mode == hms_motion) {
                    // 0x100020dd gathers every tile before 0x1000218a writes
                    // any back. Use the untouched group input instead of a tile stack.
                    const auto sx = x + static_cast<std::int8_t>(unpacked[0]);
                    const auto sy = y + static_cast<std::int8_t>(unpacked[1]);
                    if (sx < 0 || sy < 0 || sx + 8 > width || sy + 8 > height)
                        throw std::runtime_error("HMS motion vector outside plane");
                    source = previous.data() + sy * width + sx;
                    stride = width;
                }
                for (std::int64_t row = 0; row < 8; ++row)
                    std::memcpy(dest + row * width, source + row * stride, 8);
            }
            unpacked = unpacked.subspan(block_bytes);
        }
    }
    if (!unpacked.empty()) throw std::runtime_error("Excess HMS block data");
}
} // namespace boarder
