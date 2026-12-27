#include "shadow_projection.hpp"
#include "ride_forces.hpp"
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

// G 100cb7d0. Positive Y is down. The search runs in terrain cells, but
// the two-unit stride and forty-unit budget are in world coordinates.
glm::vec3 receiver(const HeightField& grid, glm::vec3 p, glm::vec3 light) {
    const double surface = ride_surface_height(grid, p.x, p.z);
    if (surface < p.y) {
        p.y = float(surface);
        return p;
    }

    const glm::vec3 ray = light - p;
    const float scale = 1.f / grid.spacing;
    glm::vec3 step = unit(ray, glm::dot(ray, ray)) * (2.f * scale);
    p *= scale;
    double height = 0;
    for (int remaining = 40; remaining > 0; remaining -= 2) {
        p -= step;
        height = ride_surface_cell_height(grid, p.x, p.z);
        if (height < p.y) {
            if (p.y - height < .02f) break;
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

std::size_t project_shadow(const HeightField& grid, const ShadowLight& light, glm::vec3 origin,
                           std::span<const glm::vec3> points, std::span<const ShadowLink> links,
                           const std::array<glm::vec3, 4>& board, std::span<ShadowCorner> output) {
    std::size_t count = 0;
    const auto emit = [&](glm::vec3 offset) {
        auto p = receiver(grid, origin + offset, light.position);
        const auto color = lighting(grid, light, p);
        p.y -= .15f;
        output[count++] = {p, color};
    };
    const auto projected = [&](glm::vec3 v) {
        return glm::cross(light.direction, glm::cross(v, light.direction));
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
        const auto side = glm::cross(along, light.direction);
        const auto start = a - link.from_radius * along, end = b + link.to_radius * along;
        emit(start - link.from_radius * side);
        emit(start + link.from_radius * side);
        emit(end + link.to_radius * side);
        emit(end - link.to_radius * side);
    }
    if (output.size() - count < 4) return 0;
    emit(board[0]);
    emit(board[1]);
    emit(board[3]);
    emit(board[2]);
    return count;
}
} // namespace boarder
