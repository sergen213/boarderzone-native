#include "board_trail.hpp"
#include "board_corners.hpp"
#include "ride_forces.hpp"
#include "ride_surface.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace boarder {
namespace {
const Setting& last_trail_setting(const Settings& entries, std::string_view name) {
    for (auto it = entries.rbegin(); it != entries.rend(); ++it)
        if (it->name == name) return *it;
    throw std::runtime_error("Missing board trail " + std::string(name));
}
} // namespace

std::string board_trail_material_file(const Settings& settings) {
    return text(last_trail_setting(settings, "snow_trail_material_file"));
}

const Settings& trail_material_settings(const Settings& materials) {
    // HMG_3DE US 10013170 / EU 10013120 prepend exact material blocks.
    // G 1004ea29 keeps the list head.
    return last_trail_setting(materials, "material").children;
}

std::string trail_material_texture(const Settings& selected_material) {
    // HTL also assigns exact keys in order.
    return text(last_trail_setting(selected_material, "texture"));
}

std::string board_trail_texture(const Settings& materials) {
    return trail_material_texture(trail_material_settings(materials));
}

TrailSettings TrailSettings::load(const Settings& settings) {
    // G 1008649c constructs a fresh set of defaults, then 1004e8f0
    // assigns every registered occurrence in stream order.
    TrailSettings result{20, 1, .3f, .8f, .15f, 1, 15, 10, 10};
    for (const auto& field : settings) {
        const auto parameter = [&](float low, float high) {
            const float value = number(field);
            if (!(value >= low && value <= high)) throw std::runtime_error("Invalid board trail " + field.name);
            return value;
        };
        const auto count = [&](unsigned low, unsigned high) {
            const float value = parameter(low, high);
            if (std::trunc(value) != value) throw std::runtime_error("Noninteger board trail " + field.name);
            return unsigned(value);
        };
        if (field.name == "snow_trail_lenght") result.length = parameter(.001f, 10000);
        else if (field.name == "snow_trail_width") result.width = parameter(0, 10);
        else if (field.name == "snow_trail_depth") result.depth = parameter(0, 100);
        else if (field.name == "snow_trail_alpha") result.alpha = parameter(0, 1);
        else if (field.name == "snow_trail_yoff") result.lift = parameter(0, 1);
        else if (field.name == "snow_trail_impact") result.impact = parameter(0, 100);
        else if (field.name == "snow_trail_polycount") result.segments = count(1, 4096);
        else if (field.name == "snow_trail_tile") result.tiles = count(0, 65535);
        else if (field.name == "snow_trail_lifetime") result.retained = unsigned(parameter(0, 1024));
    }
    if ((result.segments + 1) * (result.retained + 1) > 65536)
        throw std::runtime_error("Too many board trail rows");
    return result;
}

BoardTrail::BoardTrail(TrailSettings settings)
    : settings_(settings), rows_((settings.segments + 1) * (settings.retained + 1)), lengths_(settings.retained + 1) {}

void BoardTrail::reset() {
    active_ = completed_ = 0;
    lengths_[0] = 0;
    contact_.direction = glm::vec3(0);
    reposition();
}

bool BoardTrail::close_strip() {
    // G 1004f530: hiding a rider finishes the current strip but freezes
    // the sampling phase. Repeated hidden ticks cannot evict more strips.
    if (!lengths_[active_]) return false;
    finish();
    return true;
}

void BoardTrail::reposition() {
    // G 1004f450: a recovery preserves finished strips, unlike race restart.
    close_strip();
    tick_ = 0;
    progress_ = 0;
    previous_.fill(glm::vec3(0));
    contact_.gaps.fill(0);
}

std::span<const TrailRow> BoardTrail::strip(unsigned index) const {
    const auto slot = (active_ + lengths_.size() - completed_ + index) % lengths_.size();
    return std::span(rows_).subspan(slot * (settings_.segments + 1), lengths_[slot]);
}

void BoardTrail::write(unsigned row, const TrailRow& profile) {
    auto& dest = rows_[active_ * (settings_.segments + 1) + row];
    dest = profile;
    dest.v = float(double(progress_) / settings_.segments * settings_.tiles);
    lengths_[active_] = row + 1;
}

void BoardTrail::finish() {
    // G 1004fc08: lifetime counts completed meshes, not elapsed seconds.
    completed_ = std::min(completed_ + 1, settings_.retained);
    active_ = (active_ + 1) % lengths_.size();
    lengths_[active_] = 0;
}

namespace {
double squared_length(glm::dvec3 v) {
    return v.z * v.z + v.y * v.y + v.x * v.x;
}

glm::vec3 unit(glm::vec3 v) {
    const glm::dvec3 direction(v);
    const float squared = float(squared_length(direction));
    return squared == 0 ? glm::vec3(0, 0, 1) : glm::vec3(direction * ride_inverse_root(squared));
}

// G 1007bea4, 1008f370, 10051160. The board uses opposite corners,
// not the sideways offset used by the hand and body trails.
std::array<glm::vec3, 3> contact_points(glm::vec3 center, const glm::mat3& orientation,
                                       glm::vec2 half_extent, BoardSlip slip, float width) {
    static constexpr unsigned corners[4][4] = {{0,2,3,1}, {1,3,2,0}, {2,0,1,3}, {3,1,0,2}};
    const auto& order = corners[slip.quadrant()];
    const auto board = board_world_corners(center, orientation[0], orientation[2], half_extent);
    // HTL 10005760 stores the sum of the first three corners before
    // G 100511cd adds the fourth. The center also drives strip rollover.
    const glm::vec3 sum{glm::dvec3(board[0]) + glm::dvec3(board[1]) + glm::dvec3(board[2])};
    center = (sum + board[3]) * .25f;
    // G 10051242 calls the longitudinal cosine, not the sideways one.
    const double blend = std::max(0., std::abs(slip.forward) - .9f) * 5;
    const float keep = float(1 - blend), shift = float(blend);
    std::array<glm::vec3, 3> points;
    points[1] = center;
    for (unsigned side = 0; side < 2; ++side) {
        const glm::vec3 point{glm::dvec3(board[order[side]]) * double(keep) +
                              glm::dvec3(board[order[side + 2]]) * double(shift)};
        points[side * 2] = center + glm::vec3((glm::dvec3(point) - glm::dvec3(center)) * double(width));
    }
    return points;
}
} // namespace

void BoardTrail::sample(const HeightField& grid, const SnowCover& cover, glm::vec3 center,
                        const glm::mat3& orientation, glm::vec2 half_extent, BoardSlip slip) {
    auto points = contact_points(center, orientation, half_extent, slip, settings_.width);
    std::array<float, 3> gaps;
    for (unsigned i = 0; i < points.size(); ++i) {
        auto& point = points[i];
        const float height = float(ride_surface_height(grid, point.x, point.z));
        gaps[i] = std::abs(height - point.y);
        point.y = height;
    }
    sample_strip(grid, cover, points, gaps, nullptr);
}

void BoardTrail::sample_contact(const HeightField& grid, const SnowCover& cover, glm::vec3 first,
                                const glm::vec3* second) {
    // G 1004f1f5 and 1004f20f join at 1004f212 with different projections.
    project_trail(contact_, previous_, grid, cover, settings_.width, first, second);
    sample_strip(grid, cover, contact_.points, contact_.gaps, &contact_.direction);
}

void BoardTrail::sample_strip(const HeightField& grid, const SnowCover& cover, const Section& points,
                              const std::array<float, 3>& gaps, const glm::vec3* projected_direction) {
    const auto& center = points[1];
    // G 1004f212: distance is from the last committed row. The teleport
    // test keeps both operands live; only the progress ratio reloads them.
    const double step = double(settings_.length) / settings_.segments;
    const double distance = std::sqrt(squared_length(glm::dvec3(center) - glm::dvec3(previous_[1])));
    if (distance > 2 * step) {
        progress_ = 0;
        lengths_[active_] = 0;
    }
    const double fraction = double(float(distance)) / float(step);
    const bool out_of_reach = gaps[1] > settings_.depth;
    progress_ = float(std::floor(progress_) + (fraction > 0 ? std::min(fraction, 1.) : .01f));
    if (out_of_reach && !lengths_[active_]) {
        if (fraction >= 1) previous_ = points;
        return;
    }
    // Hand/body shading uses the direction retained by the projector. The
    // board path derives its direction from the previous three lanes.
    const glm::dvec3 direction(projected_direction ? *projected_direction :
        unit(glm::vec3(glm::dvec3(center - previous_[0]) + glm::dvec3(center - previous_[1]) +
                       glm::dvec3(center - previous_[2]))));
    if (fraction >= 1) previous_ = points;

    // G 10050590: a single depth at the center but three independent
    // solidity samples. Lighting changes at the sides, not the mesh shape.
    TrailRow profile{};
    const double depth = cover.trail_depth(center.x, center.z);
    for (unsigned i = 0; i < 3; ++i) {
        auto& lane = profile.lanes[i];
        lane.surface = points[i];
        lane.normal = lane.light_normal = ride_surface_normal(grid, points[i].x, points[i].z);
        // G 100506ac..10050732 spills the first two differences, but
        // divides the last one directly. Only the first solidity spills.
        const double penetration = std::max(0., depth - gaps[i]);
        const float coverage = depth > 0 ? float((i == 2 ? penetration : float(penetration)) / depth) : 0;
        if (i != 1) {
            const glm::vec3 offset(glm::dvec3(points[i]) + glm::dvec3(0, -coverage, 0) - glm::dvec3(center));
            const glm::dvec3 edge(offset);
            const glm::vec3 slope(i == 0 ? glm::cross(direction, edge) : glm::cross(edge, direction));
            lane.light_normal = unit(glm::vec3(glm::dvec3(lane.normal) + double(settings_.impact) * glm::dvec3(slope)));
        }
        const double solidity = cover.trail_solidity(points[i].x, points[i].z);
        const double loose = 1 - (i == 0 ? float(solidity) : solidity);
        lane.alpha = std::clamp(float(loose * coverage * settings_.alpha), 0.f, 1.f);
    }
    const auto begin = [&] {
        progress_ = .01f;
        write(0, profile);
    };
    if (!lengths_[active_]) begin();
    if (progress_ >= settings_.segments) {
        progress_ = float(settings_.segments);
        write(settings_.segments, profile);
        finish();
        if (out_of_reach) return;
        begin();
    }
    write(unsigned(std::ceil(progress_)), profile);
    if (out_of_reach) finish();
}
} // namespace boarder
