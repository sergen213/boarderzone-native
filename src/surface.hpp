#pragma once
#include "installation.hpp"
#include <array>
#include <iosfwd>
#include <optional>
#include <glm/vec3.hpp>

namespace boarder {
double surface_height(const HeightField& grid, double world_x, double world_z);
struct SurfacePoint {
    double height;
    glm::dvec3 normal; // Original world coordinates: up is negative Y.
};
SurfacePoint surface_point(const HeightField& grid, double world_x, double world_z);
inline constexpr unsigned max_material_tiles = 4 * 1024 * 1024 / 256;
struct MaterialBlend {
    unsigned first, second, first_weight, second_weight;
};
struct MaterialSummary {
    std::uint32_t columns, rows;
    std::array<std::uint32_t, 4> tile_counts{};
    MaterialBlend center{};
};
MaterialSummary inspect_material_map(const fs::path& file);

// Studio retains the encoded stream so unchanged tiles need never be repacked.
// An index here counts samples in file order (tile first, then local row/column).
class MaterialTiles {
public:
    MaterialTiles(const fs::path& file, unsigned palette_size);
    static MaterialTiles from_bytes(std::string bytes, unsigned palette_size);
    unsigned columns() const { return columns_; }
    unsigned rows() const { return rows_; }
    const std::string& bytes() const & { return bytes_; }
    std::string bytes() &&;
    std::string_view tile(unsigned number) const;
    MaterialBlend sample(unsigned index) const;
private:
    MaterialTiles() = default;
    void decode(unsigned palette_size);
    unsigned columns_, rows_;
    std::string bytes_;
    std::vector<std::uint32_t> offsets_;
};

// Level-zero dimensions and coordinates are in samples, not 16-by-16 tiles.
class MaterialMap {
public:
    explicit MaterialMap(const fs::path& file);
    explicit MaterialMap(const MaterialTiles& tiles);
    static MaterialMap from_masks(const MaterialTiles& base, unsigned palette_size);
    const MaterialTiles* generated_level(unsigned level) const;
    unsigned columns() const { return columns_; }
    unsigned rows() const { return rows_; }
    MaterialBlend sample(unsigned column, unsigned row) const;
private:
    unsigned columns_, rows_;
    std::vector<std::array<std::uint8_t, 4>> samples_;
    // Only authored masks generate display maps. Keep compressed levels with
    // contact data so replay and the renderer can't pick an older file.
    std::optional<std::array<MaterialTiles, 3>> generated_;
    void decode(std::istream& input);
};
} // namespace boarder
