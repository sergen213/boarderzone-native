#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <glm/vec3.hpp>
#include <span>

namespace boarder {
struct HeightField;

struct ShadowLink {
    unsigned from, to;
    float from_radius, to_radius;
};

struct ShadowLight {
    glm::vec3 position, direction, color; // World position and unit vector from origin toward light.
    float intensity, range_squared; // FLT_MAX intensity selects sunlight.
};

struct ShadowCorner {
    glm::vec3 position;
    std::uint32_t color;
};

// Points and board are world-axis offsets from origin. Board storage order is
// (-X,+Z), (+X,+Z), (-X,-Z), (+X,-Z) before posing. Reserve four corners
// per link plus four for the board. Returns the number of world-space corners.
std::size_t project_shadow(const HeightField& grid, const ShadowLight& light, glm::vec3 origin,
                           std::span<const glm::vec3> points, std::span<const ShadowLink> links,
                           const std::array<glm::vec3, 4>& board, std::span<ShadowCorner> output);
} // namespace boarder
