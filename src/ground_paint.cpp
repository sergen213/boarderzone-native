#include "ground_paint.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace boarder {
namespace {
unsigned checked_materials(const MaterialMap& map, unsigned columns, unsigned rows, unsigned palette_size) {
    unsigned used = 0;
    const auto include = [&](unsigned id) {
        if (id >= palette_size || id >= std::numeric_limits<unsigned>::digits)
            throw std::runtime_error("Ground material ID outside material list");
        used |= 1u << id;
    };
    for (unsigned z = 0; z < rows; ++z) {
        for (unsigned x = 0; x < columns; ++x) {
            const auto blend = map.sample(x, z);
            // Tag 1 stores two independent weights. Transition triangles
            // start with the raw first ID even at weight zero.
            include(blend.first);
            if (blend.second_weight) include(blend.second);
        }
    }
    return used;
}

// Installation retains the winning file's path. Key normalization changes
// case and separators, not length; compare roots even for mixed-case folders.
std::string_view owner(const fs::path& file, std::size_t key_length) {
    std::string_view path = file.native();
    path.remove_suffix(key_length);
    return path;
}

unsigned sample_index(unsigned vertex, unsigned cells, unsigned samples) {
    if (vertex >= cells) return samples - 1;
    if (cells == samples) return vertex;
    return std::uint64_t(vertex) * samples / cells;
}
} // namespace

GroundPaint::GroundPaint(const Installation& game, const std::string& path, const MaterialMap& base,
                         unsigned mesh_columns, unsigned mesh_rows, float world_step, unsigned palette_size,
                         std::set<std::string>& warnings, unsigned validated_base_materials)
    : base_(base), columns_(mesh_columns), rows_(mesh_rows), sample_columns_(base.columns()),
      sample_rows_(base.rows()), base_materials_(validated_base_materials) {
    if (!columns_ || !rows_) throw std::runtime_error("Invalid ground mesh dimensions");
    inverse_fine_columns_ = .5f / float(columns_);
    inverse_fine_rows_ = .5f / float(rows_);
    if (!base_materials_) base_materials_ = checked_materials(base_, base_.columns(), base_.rows(), palette_size);
    used_ = base_materials_;

    // G 100af2eb truncates the world step before 100afdd0 selects a level.
    // Paint density affects how samples repeat, not which file is read.
    if (!(world_step >= 2 && world_step < 9)) return;
    const unsigned stride = static_cast<unsigned>(world_step);
    if (stride != 2 && stride != 4 && stride != 8) return;
    const unsigned level = stride == 2 ? 1 : stride == 4 ? 2 : 3;
    std::string key;
    if (const auto* generated = base_.generated_level(level)) {
        filtered_.emplace(*generated);
    } else {
        key = resource_key(path);
        key += static_cast<char>('0' + level);
        const auto file = game.files().find(key);
        if (file == game.files().end()) {
            warnings.insert("Missing ground paint level: " + key + "; using base map");
            return;
        }
        if (owner(game.require(path), path.size()) != owner(file->second, key.size())) {
            warnings.insert("Ground paint level from a different overlay: " + key + "; using base map");
            return;
        }
        filtered_.emplace(file->second);
    }

    // G 100c5620 rounds storage up to tiles but halves the logical sample
    // dimensions independently. Padding is neither drawn nor palette data.
    const auto padded = [](unsigned samples) { return (samples + 15) / 16 * 16; };
    sample_columns_ = base_.columns() / stride;
    sample_rows_ = base_.rows() / stride;
    const auto& map = *filtered_;
    if (map.columns() != padded(sample_columns_) || map.rows() != padded(sample_rows_))
        throw std::runtime_error("Ground paint level dimensions do not match base map: " +
                                 (key.empty() ? "generated level " + std::to_string(level) : key));
    used_ |= checked_materials(map, sample_columns_, sample_rows_, palette_size);
}

MaterialBlend GroundPaint::sample(unsigned x, unsigned z) const {
    const unsigned column = sample_index(x, columns_, sample_columns_);
    unsigned row = sample_index(z, rows_, sample_rows_);
    // G 100c5790 switches to the fill at the last repetition, not the
    // start of the last sample. 100c56c0 ANDs the absolute column with
    // (local row << 4) | 15, leaving the tile itself unchanged.
    if (columns_ >= sample_columns_ && x >= columns_ - 1)
        row &= ~15u | (column >> 4);
    return (filtered_ ? *filtered_ : base_).sample(column, row);
}

MaterialBlend GroundPaint::sample_seam(unsigned x, unsigned z) const {
    // G 10050c60/10050ca0 narrow before rounding, then clamp the logical
    // indices. The transition lookup bypasses the ordinary span's row fill.
    const auto nearest = [](unsigned i, float reciprocal, unsigned samples) {
        const float scaled = float(double(i) * reciprocal * samples);
        return std::min(unsigned(std::nearbyint(scaled)), samples - 1);
    };
    return (filtered_ ? *filtered_ : base_).sample(nearest(x, inverse_fine_columns_, sample_columns_),
                                                 nearest(z, inverse_fine_rows_, sample_rows_));
}
} // namespace boarder
