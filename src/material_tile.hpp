#pragma once
#include "surface.hpp"
#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace boarder {
using MaterialTile = std::array<MaterialBlend, 256>;
using MaterialPlane = std::array<std::uint8_t, 256>;
inline constexpr unsigned no_material_layer = 255;
inline constexpr std::array<unsigned, 4> material_tile_payload_sizes{0, 4, 258, 512};

// Tiles are in row-major order. The result includes a four-byte little-endian tag.
// An absent layer ID stands for an inactive slot initialized to zero. The count
// overload preserves the physical IDs when inactive slots have been written to.
std::string pack_material_tile(const MaterialTile& samples, const MaterialTile* left, unsigned palette_size);
std::string pack_material_tile(const MaterialTile& samples, const MaterialTile* left, unsigned palette_size,
                               const MaterialPlane& layer_counts);

MaterialTile decode_material_tile(std::string_view encoded);

// For readers that have already validated the tag, payload length and sample index.
inline MaterialBlend decode_material_tile_sample(unsigned tag, const unsigned char* payload, unsigned index) {
    switch (tag) {
    case 0: return {0, 0, 255, 0};
    case 1: return {payload[2], payload[3], payload[0], payload[1]};
    case 2: {
        const unsigned weight = payload[index + 2];
        if (!weight) return {payload[1], payload[0], 255, 0};
        return {payload[0], payload[1], weight, 255 - weight};
    }
    default: {
        const unsigned ids = payload[256 + index], weight = payload[index];
        return {ids & 15, ids >> 4, weight, 255 - weight};
    }
    }
}
} // namespace boarder
