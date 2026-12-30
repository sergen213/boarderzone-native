#pragma once

#include <cmath>
#include <cstdint>
#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/packing.hpp>
#include <glm/vec3.hpp>
#include <limits>
#include <numbers>
#include <span>
#include <vector>

namespace boarder {
// The stock courses span a few thousand units. Alpine also contains a corrupt
// outer control near 1e31: retain it for raster compatibility, not for a BVH.
inline bool shadow_coordinate(float value) { return std::abs(value) <= 65536.f; }

inline bool append_shadow_triangle(std::vector<glm::vec3>& triangles, glm::vec3 a, glm::vec3 b, glm::vec3 c) {
    const auto valid = [](glm::vec3 p) {
        return shadow_coordinate(p.x) && shadow_coordinate(p.y) && shadow_coordinate(p.z);
    };
    if (!valid(a) || !valid(b) || !valid(c)) return false;
    const auto area = glm::cross(b - a, c - a);
    if (glm::dot(area, area) <= 1e-12f) return false;
    triangles.push_back(a);
    triangles.push_back(b);
    triangles.push_back(c);
    return true;
}

// The raster path interpolates the already clamped, packed vertex lights.
inline glm::vec3 triangle_light(std::uint32_t a, std::uint32_t b, std::uint32_t c) {
    return glm::vec3(glm::unpackUnorm4x8(a) + glm::unpackUnorm4x8(b) + glm::unpackUnorm4x8(c)) / 3.f;
}

struct SnowPatch {
    float height;
    glm::vec3 normal;
    glm::vec3 light; // Original vertex light, before texture modulation or packing.
    glm::vec3 reflected; // One bounce of incident light, never a previous bounce.
    float cover;

    void reflect(glm::vec3 sky, glm::vec3 albedo) {
        const auto direct = glm::clamp(light - sky, 0.f, 1.f);
        // Some of the donor's visible sky scatters into nearby snow. Red
        // travels less far through snow; leave the authored lamp color alone.
        constexpr glm::vec3 sky_scatter(.35f, .42f, .50f);
        reflected = albedo * (direct + sky_scatter * glm::clamp(sky, 0.f, 1.f));
    }
};

inline constexpr int snow_radius = 4;

// Integrate a single diffuse bounce in eight directions over square rings of
// terrain cells. Each tap represents `ring` horizontal cells (8*ring per
// ring). Horizontal area models snow collecting less on steeper slopes.
inline glm::vec3 snow_irradiance(std::span<const SnowPatch> patches, int width, int x, int z, float spacing) {
    const auto& receiver = patches[z * width + x];
    if (!receiver.cover || !shadow_coordinate(receiver.height)) return {};
    const int height = int(patches.size()) / width;
    glm::vec3 irradiance(0);
    for (int dz = -1; dz <= 1; ++dz) {
        for (int dx = -1; dx <= 1; ++dx) {
            if (!dx && !dz) continue;
            float horizon = -std::numeric_limits<float>::infinity();
            for (int ring = 1; ring <= snow_radius; ++ring) {
                const int column = x + dx * ring, row = z + dz * ring;
                if (column < 0 || column >= width || row < 0 || row >= height) break;
                const auto& source = patches[row * width + column];
                if (!shadow_coordinate(source.height)) break;
                // With +Y down, only a steeper rise can clear nearer ground.
                const float rise = (receiver.height - source.height) / ring;
                if (rise <= horizon) continue;
                horizon = rise;
                if (!source.cover) continue;
                // Measure the ray in units of ring * spacing; this cancels
                // spacing² in patch area against the falloff denominator.
                const glm::vec3 ray(dx, -rise / spacing, dz);
                const float incoming = glm::dot(receiver.normal, ray);
                const float outgoing = -glm::dot(source.normal, ray);
                if (incoming <= 0 || outgoing <= 0) continue;
                const float squared = glm::dot(ray, ray);
                if (!std::isfinite(squared)) continue;
                // Both cosines still contain |ray|. Divide by r² again for falloff.
                const float weight = (incoming * outgoing / squared) / (ring * std::numbers::pi_v<float> * squared);
                irradiance += source.reflected * weight;
            }
        }
    }
    return irradiance * receiver.cover;
}
} // namespace boarder
