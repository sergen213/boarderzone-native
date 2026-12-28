#pragma once

#include <cstdint>
#include <span>

namespace boarder {
enum HmsBlockMode : unsigned {
    hms_literal = 0x10,
    hms_motion = 0x30,
    hms_mono = 0x40,
    hms_delta = 0x50,
};

constexpr unsigned hms_bytes_per_block(unsigned mode) {
    switch (mode) {
    case hms_literal:
    case hms_delta: return 64;
    case hms_motion: return 2;
    case hms_mono: return 1;
    default: return 0;
    }
}

// Apply one group to a top-down 8-bit plane. Motion reads a snapshot taken
// before the group; deltas add to the component values already in next.
void apply_hms_group(std::span<std::uint8_t> next, std::span<const std::uint8_t> previous,
                     unsigned width, unsigned mode, std::span<const std::uint8_t> mask,
                     std::span<const std::uint8_t> unpacked);
} // namespace boarder
