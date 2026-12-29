#pragma once

#include <cstdint>
#include <vector>

namespace boarder {
inline constexpr unsigned snow_crust_size = 512;

// Repeatable RGBA8 tiles, rows in increasing tile Z. Decode RG as
// (sample * 255 - 128) / 127; B is UNORM height and A is opaque.
std::vector<std::uint8_t> snow_crystals(); // RG is the XZ of an upward unit normal.
std::vector<std::uint8_t> snow_clods();    // Multiply decoded RG by 6 for the height gradients.
} // namespace boarder
