#include "shadow_projection.hpp"
#include "board_corners.hpp"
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

// G 100cb7d0. Positive Y is down. March away from the light in terrain
// cells; the stride and budget are in world units, the tolerance in cells.
glm::vec3 receiver(const HeightField& grid, glm::vec3 p, glm::vec3 toward_light,
                   int stride, int budget, float tolerance) {
    const double surface = ride_surface_height(grid, p.x, p.z);
    if (surface < p.y) {
        p.y = float(surface);
        return p;
    }

    const float scale = 1.f / grid.spacing;
    glm::vec3 step = toward_light * (float(stride) * scale);
    p *= scale;
    double height = 0;
    // G 100cb902 charges the original stride even after halving the
    // displacement. A positive remainder still buys one complete trial.
    for (int remaining = budget; remaining > 0; remaining -= stride) {
        p -= step;
        height = ride_surface_cell_height(grid, p.x, p.z);
        if (height < p.y) {
            if (p.y - height < tolerance) break;
            p += step;
            step *= .5f;
        }
    }
    // Even an undone final step supplies the last sampled height.
    p.y = float(height);
    // G 100cb924 inverts the stored float reciprocal, not the authored spacing.
    const double world = 1. / scale;
    return {float(p.x * world), float(p.y * world), float(p.z * world)};
}

std::uint32_t pack(glm::vec3 rgb) {
    const auto byte = [](float channel) { return std::uint32_t(std::lrint(double(channel) * 255)) & 255u; };
    return byte(rgb.r) | (byte(rgb.g) << 8) | (byte(rgb.b) << 16) | 0xff000000u;
}

std::uint32_t lighting(const HeightField& grid, const ShadowLight& light, glm::vec3 p) {
    if (light.intensity == std::numeric_limits<float>::max()) {
        const auto normal = ride_surface_normal(grid, p.x, p.z);
        return pack(light.color * glm::dot(normal, light.direction));
    }
    const auto v = light.position - p;
    const float squared = glm::dot(v, v);
    if (squared > light.range_squared || squared == 0) return 0;
    const float cosine = glm::dot(ride_surface_normal(grid, p.x, p.z), unit(v, squared));
    if (cosine <= 0) return 0;
    const auto rgb = light.color * (cosine / std::max(squared, .001f)) * light.intensity;
    return pack(glm::clamp(rgb, 0.f, 1.f));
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
    // G 1008f270 subtracts the endpoint only after the four float stores.
    for (auto& corner : corners) corner -= rider;
    return corners;
}

glm::vec3 stream_shadow_receiver(const HeightField& grid, glm::vec3 point, glm::vec3 toward_light) {
    return receiver(grid, point, toward_light, 4, 50, .01f);
}

std::size_t project_shadow(const HeightField& grid, const ShadowLight& light, glm::vec3 origin,
                           std::span<const glm::vec3> points, std::span<const ShadowLink> links,
                           const std::array<glm::vec3, 4>& board, std::span<ShadowCorner> output) {
    std::size_t count = 0;
    const auto emit = [&](glm::vec3 offset) {
        const auto point = origin + offset;
        const auto ray = light.position - point;
        auto p = receiver(grid, point, unit(ray, glm::dot(ray, ray)), 2, 40, .02f);
        const auto color = lighting(grid, light, p);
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
        return cross(light.direction, cross(v - origin, light.direction));
    };
    // G 100a8330: orient the strip in the light plane but extend the
    // unprojected endpoints, so every corner casts its own terrain ray.
    for (const auto& link : links) {
        const auto a = points[link.from], b = points[link.to];
        const auto delta = projected(b) - projected(a);
        const float squared = glm::dot(delta, delta);
        if (squared == 0) continue;
        if (output.size() - count < 8) return 0;
        const auto along = unit(delta, squared);
        const auto side = cross(along, light.direction);
        const auto start = a - link.from_radius * along, end = b + link.to_radius * along;
        emit(start - link.from_radius * side);
        emit(start + link.from_radius * side);
        emit(end + link.to_radius * side);
        emit(end - link.to_radius * side);
    }
    if (output.size() - count < 4) return 0;
    for (const auto& corner : board) emit(corner);
    return count;
}
} // namespace boarder
