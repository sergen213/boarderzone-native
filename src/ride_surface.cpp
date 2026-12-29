#include "ride_surface.hpp"
#include "course_materials.hpp"
#include "ride_forces.hpp"
#include <algorithm>
#include "world_config.hpp"

#include <cmath>
#include <stdexcept>
#include <nlohmann/json.hpp>

namespace boarder {
namespace {
using nlohmann::json;

using Weights = std::array<double, 4>;
struct ContactAxis {
    std::array<unsigned, 4> index;
    Weights value, slope;
};

// G 100ca9f0 (height + gradient) and 100ca690 (gradient only).
// The register-held fourth coefficient is not stored to binary32.
template<bool NormalOnly>
ContactAxis contact_axis(float position, unsigned count) {
    if (!std::isfinite(position)) throw std::runtime_error("Non-finite collision coordinate");
    // Off-map launch points still contribute their fractional weights.
    // Beyond 2^24 a float has no fraction and all taps are outside the map.
    const float offset = std::clamp(position - 2.f, -0x1p24f, 0x1p24f);
    const int base = int(std::nearbyint(offset - .5f));
    ContactAxis axis;
    // G 100c8ea3, 100ca706 and 100caa67: the unsigned upper bound
    // precedes the signed lower bound, even for the two gradient queries.
    for (int i = 0; i < 4; ++i) axis.index[i] = std::min(unsigned(base + i), count - 1);
    const double t = offset - base;
    const double square = t * t;
    const double rounded = float(square);
    const double cube = (NormalOnly ? rounded : square) * t;
    const double sixth = 1.f / 6;
    const double last = cube * sixth;
    const double cubic = .5 * float(cube);
    axis.value = {float(sixth - t * .5 + rounded * .5 - last),
                  float(2.f / 3 - rounded + cubic),
                  float((rounded + t) * .5 + sixth - cubic), last};
    // G 100caadc and 100cac1f reload t² for both slope axes. The
    // normal-only path halves the live square at 100ca786 and 100ca990.
    const double half = .5 * (NormalOnly ? square : rounded);
    const double middle = 1.5 * rounded;
    axis.slope = {float(t - .5 - half), float(middle - 2 * t), float(t + .5 - middle), half};
    return axis;
}

double combine(const Weights& w, const std::array<float, 4>& samples) {
    return (w[0] * samples[0] + w[1] * samples[1]) + (w[2] * samples[2] + w[3] * samples[3]);
}

RideHeightSampler::Rows height_rows(const ContactAxis& axis, unsigned columns) {
    return {{axis.index[0] * columns, axis.index[1] * columns, axis.index[2] * columns, axis.index[3] * columns},
            axis.value};
}

std::array<float, 4> row_taps(const HeightField& grid, const ContactAxis& axis, unsigned row, float reciprocal) {
    std::array<float, 4> taps;
    for (unsigned j = 0; j < 4; ++j) taps[j] = grid.heights[row + axis.index[j]] * reciprocal;
    return taps;
}

double sample_height(const HeightField& grid, const ContactAxis& across, const RideHeightSampler::Rows& rows,
                     float reciprocal) {
    std::array<float, 4> values;
    for (unsigned i = 0; i < 4; ++i)
        values[i] = float(combine(across.value, row_taps(grid, across, rows.offsets[i], reciprocal)));
    // G 100c9047–100c9067 leaves the last sum in ST(0).
    return combine(rows.weights, values);
}

enum class CollisionQuery { height, normal, point };

template<CollisionQuery Query>
auto sample_cells(const HeightField& grid, float x, float z, float reciprocal) {
    constexpr bool NormalOnly = Query == CollisionQuery::normal;
    constexpr bool HeightOnly = Query == CollisionQuery::height;
    const auto across = contact_axis<NormalOnly>(x, grid.columns);
    const auto downhill = contact_axis<NormalOnly>(z, grid.rows);
    if constexpr (HeightOnly) {
        return sample_height(grid, across, height_rows(downhill, grid.columns), reciprocal);
    } else {
        std::array<float, 4> values, slopes;
        for (unsigned i = 0; i < 4; ++i) {
            const auto taps = row_taps(grid, across, downhill.index[i] * grid.columns, reciprocal);
            values[i] = float(combine(across.value, taps));
            slopes[i] = float(combine(across.slope, taps));
        }
        const double dx = float(combine(downhill.value, slopes)), dz = float(combine(downhill.slope, values));
        const double inv = ride_inverse_root(float(dx * dx + dz * dz + 1));
        const glm::vec3 normal(dx * inv, -inv, dz * inv);
        if constexpr (NormalOnly) return normal;
        else return SurfacePoint{double(float(combine(downhill.value, values))) * grid.spacing, glm::dvec3(normal)};
    }
}

template<CollisionQuery Query>
auto collision_surface(const HeightField& grid, float x, float z) {
    const float reciprocal = 1.f / grid.spacing;
    return sample_cells<Query>(grid, x * reciprocal, z * reciprocal, reciprocal);
}
} // namespace

double ride_surface_cell_height(const HeightField& grid, float x, float z) {
    return sample_cells<CollisionQuery::height>(grid, x, z, 1.f / grid.spacing);
}

double ride_surface_height(const HeightField& grid, float x, float z) {
    return collision_surface<CollisionQuery::height>(grid, x, z) * grid.spacing;
}

RideHeightSampler::Rows RideHeightSampler::prepare_rows(float z) const {
    return height_rows(contact_axis<false>(z * reciprocal_, grid_.rows), grid_.columns);
}

double RideHeightSampler::height(float x, const Rows& rows) const {
    const auto across = contact_axis<false>(x * reciprocal_, grid_.columns);
    return sample_height(grid_, across, rows, reciprocal_) * grid_.spacing;
}

// G 100cb7d0: positive Y is down. An already penetrating point only snaps in Y.
glm::vec3 trace_ride_surface(const HeightField& grid, glm::vec3 point, glm::vec3 direction,
                            float stride, float budget, float tolerance) {
    double height = ride_surface_height(grid, point.x, point.z);
    if (height < point.y) {
        point.y = float(height);
        return point;
    }

    const float scale = 1.f / grid.spacing;
    const double cell_stride = double(stride) * scale;
    glm::vec3 step(glm::dvec3(direction) * cell_stride);
    point *= scale;
    // Charge the full original stride even after halving the displacement.
    // The budget comparison sees the live sum; the next trial reloads it as a float.
    for (double spent = 0; spent < budget; spent = double(float(spent)) + stride) {
        point -= step;
        height = ride_surface_cell_height(grid, point.x, point.z);
        if (height < point.y) {
            if (point.y - height < tolerance) break;
            point += step;
            step *= .5f;
        }
    }
    // An undone final step still supplies the last sampled height.
    point.y = float(height);
    const double world = 1. / scale;
    return glm::vec3(glm::dvec3(point) * world);
}

SurfacePoint ride_surface_point(const HeightField& grid, float x, float z) {
    return collision_surface<CollisionQuery::point>(grid, x, z);
}

glm::vec3 ride_surface_normal(const HeightField& grid, float x, float z) {
    return collision_surface<CollisionQuery::normal>(grid, x, z);
}

unsigned material_index(double position, float reciprocal, unsigned samples) {
    // G 1009bd30: multiply a float world coordinate by the stored reciprocal
    // extent, then the integer sample count. Round to float before FISTP.
    // Assume nearest-even, without changing or relying on the host's integer rounding mode.
    const float value = float(double(float(position)) * reciprocal * samples);
    // A masked 32-bit FISTP overflow produces INT_MIN. The signed lower
    // clamp at 1009bd4d / 1009bd72 then selects the first sample.
    if (!(value > 0 && value < 0x1p31f)) return 0;
    if (value >= samples - 1) return samples - 1;
    const auto lower = unsigned(value);
    const float fraction = value - lower;
    return lower + (fraction > 0.5f || (fraction == 0.5f && (lower & 1)));
}

namespace {
json factors(const RideFactors& f) {
    return {{"friction_factor", float(f.friction_factor)}, {"fluid_friction_factor", float(f.fluid_friction_factor)},
            {"direction_friction_factor", float(f.direction_friction_factor)}, {"player_fall", float(f.player_fall)}};
}
} // namespace

RideSurface::RideSurface(const Installation& game, std::string_view config)
    : RideSurface(game, config, CourseMaterials(game, read_settings(game.require(config)))) {}

RideSurface::RideSurface(const Installation& game, std::string_view config, const CourseMaterials& palette)
    : grid_(read_terrain(game, config)), map_(palette.load(game, grid_)),
      inverse_width_(1.f / (grid_.columns * grid_.spacing)),
      inverse_depth_(1.f / (grid_.rows * grid_.spacing)) {
    materials_.reserve(palette.configs.size());
    for (const auto& config_file : palette.configs) {
        auto file = resource_key(config_file);
        const auto fields = read_settings(game.require(file));
        // G 100c2f0c–100c31c7: each material starts with its own registered defaults.
        RideMaterial material{std::move(file), ground_material_name(fields), {1, 1, 1, 0}, 0, .4f, .1f};
        for (const auto& field : fields) {
            if (field.name == "friction_factor") material.factors.friction_factor = number(field);
            else if (field.name == "fluid_friction_factor") material.factors.fluid_friction_factor = number(field);
            else if (field.name == "direction_friction_factor") material.factors.direction_friction_factor = number(field);
            else if (field.name == "player_fall") material.factors.player_fall = number(field);
            else if (field.name == "snow_depth_player") material.snow_depth_player = number(field);
            else if (field.name == "snow_depth") material.snow_depth = number(field);
            else if (field.name == "snow_solidity") material.snow_solidity = number(field);
        }
        materials_.push_back(std::move(material));
    }
}

const RideMaterial& RideSurface::material(unsigned id) const {
    if (id >= materials_.size()) throw std::runtime_error("Unknown ground material ID: " + std::to_string(id));
    return materials_[id];
}

RideSurfaceSample RideSurface::sample(double x, double z) const {
    const auto point = ride_surface_point(grid_, float(x), float(z));
    const auto column = material_index(x, inverse_width_, map_.columns());
    const auto row = material_index(z, inverse_depth_, map_.rows());
    const auto tile = map_.sample(column, row);
    // G 100983b7–10098404 reads both entries even for zero weight. Tag 1 can
    // encode unrelated bytes: neither infer a complement nor renormalize.
    const auto& a = material(tile.first).factors;
    const auto& b = material(tile.second).factors;
    // The rider caches both weights as floats at 100983f9 and 10098404.
    // The separate position queries at 100b8e50/100b8f00 omit these stores.
    const float first = tile.first_weight * (1.f / 255.f);
    const float second = tile.second_weight * (1.f / 255.f);
    const auto blend = [&](double RideFactors::*field) {
        return first * (a.*field) + second * (b.*field);
    };
    // G 1009be00, 1009bde0, 1009bdc0 and the inline blend at 1009889f.
    return {point, column, row, tile, first, second,
            {blend(&RideFactors::friction_factor), blend(&RideFactors::fluid_friction_factor),
             blend(&RideFactors::direction_friction_factor), blend(&RideFactors::player_fall)}};
}

json inspect_ride_surface(const Installation& game, std::string_view course_config, double x, double z) {
    const auto config = resource_key(course_config);
    const RideSurface surface(game, config);
    const auto s = surface.sample(x, z);
    const auto layer = [&](unsigned id, unsigned byte, float weight) -> json {
        const auto& m = surface.material(id);
        return {{"id", id}, {"file", m.file}, {"name", m.name}, {"weight_byte", byte}, {"weight", weight},
                {"factors", factors(m.factors)}, {"snow_depth_player", m.snow_depth_player},
                {"snow_depth", m.snow_depth}, {"snow_solidity", m.snow_solidity}};
    };
    return {{"config", config}, {"x", x}, {"z", z}, {"height", s.height},
            {"normal", {s.normal.x, s.normal.y, s.normal.z}},
            {"column", s.column}, {"row", s.row}, {"tile_column", s.column / 16}, {"tile_row", s.row / 16},
            {"tile_index", (s.row % 16) * 16 + s.column % 16}, {"packed_word", s.packed_word()},
            {"materials", {layer(s.tile.first, s.tile.first_weight, s.first_weight),
                           layer(s.tile.second, s.tile.second_weight, s.second_weight)}},
            {"blended", factors(s.blended)},
            {"source", "Terrain spline and nearest-even material lookup; not a contact or force simulation"}};
}
} // namespace boarder
