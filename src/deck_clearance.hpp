#pragma once

#include "render/renderer.h"

#include <array>
#include <cstdint>
#include <span>

namespace boarder {
struct DeckTerrainSlab {
    glm::vec2 low, high; // Bounds of emitted base-pass triangles in X/Z.
    std::array<std::span<const std::uint32_t>, 16> indices{};
};

// Presentation only. Call for an eligible grounded rider after preparing the
// current near ground. The returned lift is in metres; subtract it from world Y
// on both the deck and skin draws. Terrain spans index the retained ground mesh.
float deck_clearance_lift(std::span<const hr::render::Vertex> deck, const glm::mat4& deck_to_world,
                          std::span<const hr::render::Vertex> near_ground,
                          std::span<const DeckTerrainSlab> slabs, glm::vec3 eye);
} // namespace boarder
