#pragma once
#include "surface.hpp"
#include <optional>
#include <set>

namespace boarder {
// The full-resolution surface remains owned by the course. Only the display
// level, when present, belongs to this view.
class GroundPaint {
public:
    // Reuse base_materials() only for the same base map and palette.
    GroundPaint(const Installation& game, const std::string& path, const MaterialMap& base,
                unsigned mesh_columns, unsigned mesh_rows, float world_step, unsigned palette_size,
                std::set<std::string>& warnings, unsigned validated_base_materials = 0);
    MaterialBlend sample(unsigned x, unsigned z) const;
    // Direct mip lookup from coordinates on the next-finer lattice.
    MaterialBlend sample_seam(unsigned x, unsigned z) const;
    unsigned base_materials() const { return base_materials_; }
    unsigned used_materials() const { return used_; }
private:
    const MaterialMap& base_;
    std::optional<MaterialMap> filtered_;
    unsigned columns_, rows_, sample_columns_, sample_rows_;
    float inverse_fine_columns_, inverse_fine_rows_;
    unsigned base_materials_, used_;
};
} // namespace boarder
