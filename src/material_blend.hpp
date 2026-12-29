#pragma once
#include "material_tile.hpp"

namespace boarder {
// Replace one weight plane and pack the rebuilt tile. A null current tile starts
// solid in the selected material; left only supplies packing context.
std::string blend_material_tile(const MaterialTile* current, const MaterialTile* left,
                                unsigned palette_size, unsigned id, const MaterialPlane& weights);
} // namespace boarder
