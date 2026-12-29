#include "material_mips.hpp"
#include "material_tile.hpp"

#include <algorithm>
#include <bit>
#include <cstdint>
#include <utility>
#include <vector>

namespace boarder {
namespace {
constexpr unsigned tile_side = 16;
constexpr unsigned half_tile = tile_side / 2;
constexpr MaterialBlend solid_zero{0, no_material_layer, 255, 0};

struct LayerWeight {
    unsigned id, weight;
};

MaterialBlend reduce_block(const MaterialTile& child, unsigned offset) {
    std::array<LayerWeight, 8> layers; // Four samples contribute at most two IDs each.
    unsigned count = 0;
    const auto add = [&](unsigned id, unsigned weight) {
        if (!weight) return;
        for (unsigned layer = 0; layer < count; ++layer) {
            if (layers[layer].id != id) continue;
            layers[layer].weight += weight;
            return;
        }
        layers[count++] = {id, weight};
    };
    for (const unsigned delta : {0u, 1u, tile_side, tile_side + 1}) {
        const auto& blend = child[offset + delta];
        add(blend.first, blend.first_weight);
        add(blend.second, blend.second_weight);
    }
    if (!count) return solid_zero; // No usable weight; do not divide by zero.
    if (count == 1) return {layers[0].id, no_material_layer, 255, 0};

    // The first swap changes the order used to break second-place ties.
    for (unsigned slot = 0; slot < 2; ++slot) {
        unsigned strongest = slot;
        for (unsigned candidate = slot + 1; candidate < count; ++candidate)
            if (layers[candidate].weight > layers[strongest].weight) strongest = candidate;
        if (strongest != slot) std::swap(layers[slot], layers[strongest]);
    }
    const auto [first, a] = layers[0];
    const auto [second, b] = layers[1];
    // G 100c2532..2550 divides before multiplying and truncates before taking the complement.
    const double scale = 255.0 / (a + b);
    const auto weight = static_cast<unsigned>(scale * a);
    return {first, second, weight, 255 - weight};
}

void reduce_quadrant(MaterialTile& output, unsigned quadrant, const MaterialTiles& source,
                     unsigned child_x, unsigned child_y, unsigned columns, unsigned rows) {
    auto* dest = output.data() + (quadrant / 2) * half_tile * tile_side + (quadrant % 2) * half_tile;
    if (child_x >= columns || child_y >= rows) {
        for (unsigned z = 0; z < half_tile; ++z)
            std::fill_n(dest + z * tile_side, half_tile, solid_zero);
        return;
    }
    const auto child = decode_material_tile(source.tile(child_y * columns + child_x));
    for (unsigned z = 0; z < half_tile; ++z)
        for (unsigned x = 0; x < half_tile; ++x)
            dest[z * tile_side + x] = reduce_block(child, 2 * (z * tile_side + x));
}

void append_word(std::string& out, std::uint32_t value) {
    if constexpr (std::endian::native == std::endian::big) value = std::byteswap(value);
    out.append(reinterpret_cast<const char*>(&value), sizeof(value));
}

MaterialTiles reduce_level(const MaterialTiles& source, unsigned palette_size) {
    const unsigned source_columns = source.columns() / tile_side;
    const unsigned source_rows = source.rows() / tile_side;
    const unsigned columns = (source_columns + 1) / 2;
    const unsigned rows = (source_rows + 1) / 2;
    std::string bytes;
    bytes.reserve(8 + columns * rows * 4);
    append_word(bytes, columns);
    append_word(bytes, rows);
    std::vector<std::size_t> first_row_offsets;
    if (columns > 1) {
        first_row_offsets.reserve(columns);
        first_row_offsets.push_back(bytes.size());
    }
    for (unsigned y = 0; y < rows; ++y) {
        for (unsigned x = 0; x < columns; ++x) {
            MaterialTile samples;
            for (unsigned quadrant = 0; quadrant < 4; ++quadrant)
                reduce_quadrant(samples, quadrant, source, 2 * x + quadrant % 2, 2 * y + quadrant / 2,
                                source_columns, source_rows);
            if (!x) {
                bytes += pack_material_tile(samples, nullptr, palette_size);
            } else {
                // G 100c6fd4 indexes the first output row even when y is nonzero.
                const auto offset = first_row_offsets[x - 1];
                const auto left = decode_material_tile(
                    std::string_view(bytes).substr(offset, first_row_offsets[x] - offset));
                bytes += pack_material_tile(samples, &left, palette_size);
            }
            if (!y && x + 1 < columns) first_row_offsets.push_back(bytes.size());
        }
    }
    return MaterialTiles::from_bytes(std::move(bytes), palette_size);
}
} // namespace

std::array<MaterialTiles, 3> build_material_mips(const MaterialTiles& base, unsigned palette_size) {
    auto first = reduce_level(base, palette_size);
    auto second = reduce_level(first, palette_size);
    auto third = reduce_level(second, palette_size);
    return {std::move(first), std::move(second), std::move(third)};
}
} // namespace boarder
