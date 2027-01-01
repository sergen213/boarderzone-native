#include "snow_contact.hpp"
#include "board_contact.hpp"
#include "surface.hpp"
#include <algorithm>
#include <cmath>
#include <glm/geometric.hpp>

namespace boarder {
namespace {
double clearance(const HeightField& grid, const TrackPoint& point) {
    return surface_height(grid, point.x, point.z) - point.y;
}

} // namespace

// The v5 origin is on the body. On a pitched landing an end of the
// board can meet the snow while the center is still out of reach.
bool near_snow(const HeightField& grid, const TrackPoint& point, glm::vec3 along) {
    for (const auto offset : board_probe_offsets) {
        const auto probe = glm::vec3(point.x, point.y, point.z) + along * offset;
        if (probe.x < 0 || probe.z < 0 || probe.x > grid.columns * grid.spacing || probe.z > grid.rows * grid.spacing) {
            if (offset == 0) break;
            continue;
        }
        const double height = surface_height(grid, probe.x, probe.z);
        const double separation = height - probe.y;
        if (separation >= -.1 && separation <= .9) return true;
    }
    return false;
}

namespace {
float blend(MaterialBlend tile, const auto& value) {
    // Either zero-weight layer can carry an unassigned palette index.
    const auto weighted = [&](unsigned id, unsigned weight) { return weight ? value(id) * weight : 0.f; };
    return (weighted(tile.first, tile.first_weight) + weighted(tile.second, tile.second_weight)) / 255.f;
}
} // namespace

std::optional<DeckSnowContact> deck_snow_contact(const HeightField& grid, const SnowCover& cover,
                                                glm::vec3 center, const glm::mat3& axes, glm::vec2 half_extent) {
    constexpr std::array<glm::vec2, 9> probes{{
        {0, 0}, {0, 1}, {0, -1}, {1, 0}, {-1, 0},
        {.7f, .7f}, {-.7f, .7f}, {.7f, -.7f}, {-.7f, -.7f},
    }};
    // The stock terrain probes reach .1 m below the deck origin. Loose snow
    // can support the board above the terrain; use the same depth as coating.
    const float reach = .1f * std::abs(axes[1].y);
    const float width = grid.columns * grid.spacing, depth = grid.rows * grid.spacing;
    float total = 0.f, rear = half_extent.y, front = -half_extent.y;
    DeckSnowContact contact{glm::vec3(0), {}, 0.f};
    for (const auto probe : probes) {
        const auto local = probe * half_extent;
        const auto point = center + axes[0] * local.x + axes[2] * local.y;
        if (point.x < 0 || point.z < 0 || point.x > width || point.z > depth) continue;
        const auto snow = cover.trail_at(point.x, point.z);
        if (snow.softness <= 0.f) continue;
        const float gap = float(ride_surface_height(grid, point.x, point.z) - point.y);
        const float loose = loose_snow_depth * snow.softness;
        if (gap < -.2f || gap >= reach + loose) continue;
        const float load = std::clamp((reach + loose - gap) / loose, 0.f, 1.f);
        total += load;
        contact.point += (point - center) * load;
        contact.snow.softness += snow.softness * load;
        contact.snow.width_scale += snow.width_scale * load;
        rear = std::min(rear, local.y);
        front = std::max(front, local.y);
    }
    if (total == 0.f) return std::nullopt;
    contact.point = center + contact.point / total;
    contact.snow.softness /= total;
    contact.snow.width_scale /= total;
    contact.half_length = .5f * (front - rear);
    return contact;
}

float SnowCover::response(float depth, float player_depth, float solidity) {
    // Scale from packed snow to loose powder, with no marks on bare pavement.
    const float loose = std::clamp(1.f - solidity, 0.f, 1.f);
    const float thickness = std::clamp(std::max(depth, player_depth), 0.f, 1.f);
    return loose * std::sqrt(thickness);
}

void SnowCover::set_world_extent(float width, float depth) {
    inverse_width = 1.f / width;
    inverse_depth = 1.f / depth;
    // G 100c6cc0 stores width separately from its reciprocal. The filter
    // at 100c556c computes the X pitch from that width, not from 1 / inv.
    material_pitch = map ? double(width) / map->columns() : 0;
}

MaterialBlend SnowCover::tile_at(float x, float z) const {
    return map->sample(material_index(x, inverse_width, map->columns()),
                       material_index(z, inverse_depth, map->rows()));
}

float SnowCover::at(float x, float z) const {
    return map ? blend(tile_at(x, z), [&](unsigned id) { return softness.at(id); }) : softness.front();
}

namespace {
struct MaterialFilter {
    MaterialBlend origin, east, south, southeast;
    float fx;
    double fz;

    float fraction(unsigned id) const {
        // G 100c55f0: match by ID at each corner, preferring the first slot.
        const auto weight = [id](MaterialBlend tile) -> double {
            if (tile.first == id) return tile.first_weight;
            if (tile.second == id) return tile.second_weight;
            return 0;
        };
        const double a = weight(origin), b = weight(south);
        const double top = a + (weight(east) - a) * fx;
        const double bottom = b + (weight(southeast) - b) * fx;
        return float((top + (bottom - top) * fz) * (1.f / 255.f));
    }
};

MaterialFilter filter_at(const SnowCover& cover, float x, float z) {
    // G 100c5410: nearest-even selects the origin, but interpolation uses
    // fractions relative to truncation, with the X sample pitch on both axes.
    const auto& map = *cover.map;
    const unsigned col = material_index(x, cover.inverse_width, map.columns());
    const unsigned row = material_index(z, cover.inverse_depth, map.rows());
    const unsigned right = std::min(col + 1, map.columns() - 1);
    const unsigned below = std::min(row + 1, map.rows() - 1);
    const double u = x / cover.material_pitch, v = z / cover.material_pitch;
    return {map.sample(col, row), map.sample(right, row), map.sample(col, below), map.sample(right, below),
            float(u - std::trunc(u)), v - std::trunc(v)};
}

double trail_property(const SnowCover& cover, const std::array<float, 16>& values, float x, float z) {
    if (!cover.map) return values.front();
    const auto filter = filter_at(cover, x, z);
    const auto amount = [&](unsigned id) {
        const float fraction = filter.fraction(id);
        return fraction == 0 ? 0. : double(values.at(id)) * fraction;
    };
    // G 10050d20 / 10050b40 / 10050e40: neighbors can supply a zero-weight
    // first ID. Gate the second by its origin weight and sum without averaging.
    // Only the filter weights are stored to floats before the profile calculation.
    const double first = amount(filter.origin.first);
    return filter.origin.second_weight ? first + amount(filter.origin.second) : first;
}
} // namespace

double SnowCover::trail_depth(float x, float z) const {
    return trail_property(*this, snow_depth, x, z);
}

double SnowCover::trail_solidity(float x, float z) const {
    return trail_property(*this, snow_solidity, x, z);
}

double SnowCover::filtered_trail_width(float x, float z) const {
    return trail_property(*this, trail_width, x, z);
}

SnowCover::Spray SnowCover::spray_at(float x, float z) const {
    if (!map) return spray.front();
    const auto filter = filter_at(*this, x, z);
    const auto amount = [&](unsigned id) {
        const float fraction = filter.fraction(id);
        if (fraction == 0) return Spray{};
        const auto& material = spray.at(id);
        return Spray{material.dust * fraction, material.stream * fraction};
    };
    // G 1011769e: only the origin's IDs participate. Even a zero first
    // weight selects two slots, and their contributions are averaged.
    const auto first = amount(filter.origin.first);
    if (filter.origin.first_weight == 255) return first;
    const auto second = amount(filter.origin.second);
    return {.5f * (first.dust + second.dust), .5f * (first.stream + second.stream)};
}

SnowCover::Trail SnowCover::trail_at(float x, float z) const {
    // Persistent restricts each material's width before its unfiltered tile blend.
    const auto width = [&](unsigned id) { return std::clamp(trail_width.at(id), 0.f, 4.f); };
    if (!map) return {softness.front(), width(0)};
    const auto tile = tile_at(x, z);
    return {blend(tile, [&](unsigned id) { return softness.at(id); }), blend(tile, width)};
}

float landing_impact(const HeightField& grid, const Trajectory& route, std::size_t index) {
    if (index < landing_lookback || route.no_contact.at(index)) return 0;
    const auto start = index - landing_lookback;
    if (!std::all_of(route.no_contact.begin() + start, route.no_contact.begin() + index,
                     [](std::uint8_t absent) { return absent != 0; })) return 0;
    return landing_impact(grid, route.points.at(index), route.points.at(index - 1),
                          route.orientations.at(index), &route.points.at(start));
}

float landing_impact(const HeightField& grid, const TrackPoint& point, const TrackPoint& previous,
                     const glm::mat3& orientation, const TrackPoint* airborne_start) {
    if (!airborne_start) return 0;
    const glm::vec3 step(point.x - previous.x, point.y - previous.y, point.z - previous.z);
    const float distance = glm::length(step);
    if (distance < 1e-5f || distance > 2.f || !near_snow(grid, point, orientation[2])) return 0;
    // A recorded contact can be an obstacle. Require both a sustained gap
    // and decreasing terrain clearance to emit a landing burst on snow.
    const double earlier = clearance(grid, *airborne_start);
    if (earlier <= 1.2) return 0;
    return float(std::clamp((earlier - clearance(grid, point)) / 1.5, 0., 1.));
}
} // namespace boarder
