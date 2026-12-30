#include "shadow_projection.hpp"
#include "board_corners.hpp"
#include "replay_clock.hpp"
#include "replay_transform.hpp"
#include "ride_forces.hpp"
#include "ride_objects.hpp"
#include "ride_surface.hpp"

#include <algorithm>
#include <cmath>
#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <limits>

namespace boarder {
namespace {
glm::vec3 unit(glm::vec3 v, float squared) {
    if (squared == 0) return {};
    const double factor = ride_inverse_root(squared);
    return {float(v.x * factor), float(v.y * factor), float(v.z * factor)};
}

double dot_zyx(glm::vec3 a, glm::vec3 b) {
    return (double(a.z) * b.z + double(a.y) * b.y) + double(a.x) * b.x;
}

glm::vec3 receiver_ray(glm::vec3 source, glm::vec3 point, glm::vec3 origin, glm::vec3 offset, bool sun) {
    const auto live = glm::dvec3(source) - glm::dvec3(point);
    auto ray = glm::vec3(live);
    const double y_squared = live.y * live.y;
    const double z_squared = double(ray.z) * ray.z;
    if (sun) {
        // G 100a7ce3 uses the still-live world X and sums live Y last.
        ray.x = float(source.x - (double(origin.x) + offset.x));
        return unit(ray, float((z_squared + double(ray.x) * ray.x) + y_squared));
    }
    // G 100a87be rounds X squared before the Y/Z sum.
    return unit(ray, float((z_squared + y_squared) + float(double(ray.x) * ray.x)));
}

std::uint32_t pack(glm::dvec3 rgb) {
    const auto byte = [](double channel) { return std::uint32_t(std::lrint(channel * 255)) & 255u; };
    return byte(rgb.r) | (byte(rgb.g) << 8) | (byte(rgb.b) << 16) | 0xff000000u;
}

std::uint32_t lighting(const HeightField& grid, const ShadowLight& light, glm::vec3 p, bool sun) {
    if (sun) {
        const auto normal = ride_surface_normal(grid, p.x, p.z);
        return pack(glm::dvec3(light.color) * dot_zyx(normal, light.direction));
    }

    const auto delta = glm::dvec3(light.position) - glm::dvec3(p);
    const auto ray = glm::vec3(delta);
    const double x_squared = double(ray.x) * ray.x;
    const float y_squared = float(delta.y * delta.y);
    const float z_squared = float(delta.z * delta.z);
    const double squared = (x_squared + y_squared) + z_squared;
    // G 100a88e3 stores the denominator but compares the live distance.
    if (squared > light.range_squared || squared == 0) return 0;
    const auto direction = unit(ray, float((double(z_squared) + y_squared) + x_squared));
    const double cosine = dot_zyx(ride_surface_normal(grid, p.x, p.z), direction);
    if (cosine <= 0) return 0;
    const double scale = cosine / std::max(float(squared), .001f) * light.intensity;
    const auto rgb = glm::vec3(glm::dvec3(light.color) * scale);
    return pack(glm::dvec3(glm::clamp(rgb, 0.f, 1.f)));
}
} // namespace

std::vector<ShadowLink> resolve_shadow_links(std::span<const ShadowMarker> markers) {
    std::vector<ShadowLink> links;
    for (unsigned from = 0; from < markers.size(); ++from) {
        const auto& source = markers[from];
        if (source.attachment.empty()) continue;
        // G 100a67b1..100a6848 skips the source and overwrites the link
        // on every match. Search backwards to get the same final target.
        for (unsigned to = unsigned(markers.size()); to > 0;) {
            --to;
            if (to == from || markers[to].name != source.attachment) continue;
            links.push_back({from, to, source.radius, markers[to].radius});
            break;
        }
    }
    return links;
}

std::size_t shadow_distance_band(glm::vec3 eye, glm::vec3 rider, std::span<const float> squared_limits) {
    // G 10014ea0: only the squared distance is stored as a float.
    const auto d = glm::dvec3(eye) - glm::dvec3(rider);
    const float squared = float(d.z * d.z + d.y * d.y + d.x * d.x);
    auto band = squared_limits.size();
    while (band && squared <= squared_limits[band - 1]) --band;
    return band;
}

std::array<glm::vec3, 4> board_shadow_offsets(const BoardFrame& board, glm::vec2 half_extent, glm::vec3 rider) {
    const auto& m = board.rotation;
    auto corners = board_world_corners(board.position, {m[0], m[3], m[6]}, {m[2], m[5], m[8]}, half_extent);
    // G 1008f270 subtracts the Geometry origin after the four float stores.
    for (auto& corner : corners) corner -= rider;
    return corners;
}

ShadowPlacement ShadowPlacement::recorded(const Trajectory& path, ReplayPair pair) {
    // G 10087fa2/ab call the ghost Geometry accessors; neither takes its
    // transform from the visible rider or uses the nominal paint fraction.
    return {interpolate_position(path.points, pair.current, pair.fraction),
            interpolate_replay_basis(path.orientations[pair.current], path.orientations[pair.next], pair.fraction)};
}

std::array<glm::vec3, 4> ShadowPlacement::place(std::span<glm::vec3> markers, const BoardFrame& board,
                                              glm::vec2 half_extent) const {
    for (auto& marker : markers) marker = basis * marker;
    return board_shadow_offsets(board, half_extent, cast_origin);
}

glm::vec3 stream_shadow_receiver(const HeightField& grid, glm::vec3 point, glm::vec3 toward_light) {
    return trace_ride_surface(grid, point, toward_light, 4, 50, .01f);
}

std::size_t project_shadow(const HeightField& grid, const ShadowLight& light, const ShadowPlacement& placement,
                           std::span<const glm::vec3> points, std::span<const ShadowLink> links,
                           const std::array<glm::vec3, 4>& board, std::span<ShadowCorner> output) {
    std::size_t count = 0;
    const bool sun = light.intensity == std::numeric_limits<float>::max();
    // Sun strips precede the board query (100a7756); lamp strips follow
    // it (100a80dc). Both sets of rays read the updated position (100a7cb6,
    // 100a8775), even when no body links survived and only the board casts.
    const auto& origin = placement.cast_origin;
    const auto& strip_origin = sun ? placement.origin : origin;
    const auto emit = [&](glm::vec3 offset) {
        const auto point = origin + offset;
        auto p = trace_ride_surface(grid, point, receiver_ray(light.position, point, origin, offset, sun), 2, 40, .02f);
        const auto color = lighting(grid, light, p, sun);
        p.y -= .15f;
        output[count++] = {p, color};
    };
    // G 100a774c and 100a82d0 store the difference and each HTL
    // cross product separately. Canceling origin algebraically can
    // resurrect a strip whose two projected endpoints coincided.
    const auto cross = [](glm::vec3 a, glm::vec3 b) {
        return glm::vec3(glm::cross(glm::dvec3(a), glm::dvec3(b)));
    };
    const auto projected = [&](glm::vec3 v) {
        return cross(light.direction, cross(v - strip_origin, light.direction));
    };
    // G 100a8330: orient the strip in the light plane but extend the
    // unprojected endpoints, so every corner casts its own terrain ray.
    for (const auto& link : links) {
        const auto a = points[link.from], b = points[link.to];
        const auto delta = projected(b) - projected(a);
        if (delta == glm::vec3(0)) continue;
        if (output.size() - count < 8) return 0;
        const auto along = unit(delta, float(dot_zyx(delta, delta)));
        const auto side = glm::dvec3(cross(along, light.direction));
        const auto from_extension = glm::dvec3(along) * double(link.from_radius);
        auto start = a - glm::vec3(from_extension);
        // The primary path keeps the source Z extension live (G 100a7994);
        // the secondary path stores all three products (G 100a84ae).
        if (sun) start.z = float(a.z - from_extension.z);
        const auto end = glm::vec3(glm::dvec3(b) + glm::dvec3(along) * double(link.to_radius));
        const auto from_width = side * double(link.from_radius);
        const auto to_width = side * double(link.to_radius);
        emit(glm::vec3(glm::dvec3(start) - from_width));
        emit(glm::vec3(glm::dvec3(start) + from_width));
        emit(glm::vec3(glm::dvec3(end) + to_width));
        emit(glm::vec3(glm::dvec3(end) - to_width));
    }
    if (output.size() - count < 4) return 0;
    for (const auto& corner : board) emit(corner);
    return count;
}
} // namespace boarder
