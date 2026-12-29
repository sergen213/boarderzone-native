#pragma once
#include "surface.hpp"

namespace boarder {
// Return levels 1–3, each built from the encoded tiles of the preceding level.
std::array<MaterialTiles, 3> build_material_mips(const MaterialTiles& base, unsigned palette_size);
} // namespace boarder
