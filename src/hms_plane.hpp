#pragma once

#include <cstdint>
#include <span>

namespace boarder {
// Apply one validated group to a top-down 8-bit plane. Start each frame with
// next copied from previous; keep previous separate until all groups finish.
void apply_hms_group(std::span<std::uint8_t> next, std::span<const std::uint8_t> previous,
                     unsigned width, unsigned mode, std::span<const std::uint8_t> mask,
                     std::span<const std::uint8_t> unpacked);
} // namespace boarder
