#pragma once
#include "surface.hpp"
#include <nlohmann/json_fwd.hpp>

namespace boarder {
struct CourseMaterials;

// The original combined and normal-only queries round different polynomial
// intermediates. Contact response uses both, not the render mesh normals.
double ride_surface_height(const HeightField& grid, float x, float z);

// Reuse the downhill spline column for queries whose Z stays fixed.
class RideHeightSampler {
public:
    struct Rows {
        std::array<unsigned, 4> offsets;
        std::array<double, 4> weights;
    };

    explicit RideHeightSampler(const HeightField& grid) : grid_(grid), reciprocal_(1.f / grid.spacing) {}
    Rows prepare_rows(float z) const;
    double height(float x, const Rows& rows) const;

private:
    const HeightField& grid_;
    float reciprocal_;
};

// For probes that already run in grid cells. Both inputs and result are in cells.
double ride_surface_cell_height(const HeightField& grid, float x, float z);
// Search opposite the supplied direction. Stride and budget are in world units;
// the penetration tolerance is in cells.
glm::vec3 trace_ride_surface(const HeightField& grid, glm::vec3 point, glm::vec3 direction,
                            float stride, float budget, float tolerance);
SurfacePoint ride_surface_point(const HeightField& grid, float x, float z);
glm::vec3 ride_surface_normal(const HeightField& grid, float x, float z);
unsigned material_index(double position, float reciprocal, unsigned samples);

// Individual factors come from float settings. Keep the weighted sums
// unrounded until each force, contact or hazard calculation consumes them.
struct RideFactors {
    double friction_factor, fluid_friction_factor, direction_friction_factor, player_fall;
};

struct RideMaterial {
    std::string file, name;
    RideFactors factors;
    float snow_depth_player, snow_depth, snow_solidity;
};

struct RideSurfaceSample : SurfacePoint {
    unsigned column, row;
    MaterialBlend tile;
    float first_weight, second_weight;
    RideFactors blended;

    // Word returned by the tile's +1c accessor at G 1009bda6.
    std::uint32_t packed_word() const {
        return tile.first_weight | (tile.second_weight << 8) | (tile.first << 16) | (tile.second << 24);
    }
};

class RideSurface {
public:
    RideSurface(const Installation& game, std::string_view course_config);
    const HeightField& terrain() const { return grid_; }
    const MaterialMap& material_map() const { return map_; }
    RideSurfaceSample sample(double x, double z) const;
    const RideMaterial& material(unsigned id) const;

private:
    RideSurface(const Installation& game, std::string_view course_config, const CourseMaterials& palette);
    HeightField grid_;
    MaterialMap map_;
    float inverse_width_, inverse_depth_;
    std::vector<RideMaterial> materials_;
};

nlohmann::json inspect_ride_surface(const Installation& game, std::string_view course_config, double x, double z);
} // namespace boarder
