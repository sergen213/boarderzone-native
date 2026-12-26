#pragma once

#include <cstdint>
#include <span>

namespace boarder {
// Compressed groups only. Output covers all selected tiles; equal-sized
// (raw) groups are read directly into the tile buffer by the packet reader.
void unpack_hms_group(std::span<const std::uint8_t> stored, std::span<std::uint8_t> output);
} // namespace boarder
