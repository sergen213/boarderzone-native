#pragma once

#include "material_tile.hpp" // IWYU pragma: keep

namespace boarder {
// Paths are resolved game resource names in palette order. An empty entry resets level zero.
MaterialTiles import_material_masks(const Installation& game, const std::vector<std::string>& paths,
                                    unsigned tile_columns, unsigned tile_rows, const MaterialTiles* initial,
                                    float world_width = 1, float world_height = 1);
} // namespace boarder
