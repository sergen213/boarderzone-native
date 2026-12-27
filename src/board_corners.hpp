#pragma once
#include <array>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

namespace boarder {
// G 1008f370 calls HTL 100021d0 on offsets 0, 12, 36, 24. Store each
// corner in world space before either the trail or shadow uses it.
inline std::array<glm::vec3, 4> board_world_corners(glm::vec3 center, glm::vec3 side, glm::vec3 forward,
                                                    glm::vec2 half_extent) {
    const auto x = glm::dvec3(side) * double(half_extent.x);
    const auto z = glm::dvec3(forward) * double(half_extent.y);
    const glm::dvec3 origin(center);
    return {(-x + z) + origin, (x + z) + origin, (x - z) + origin, (-x - z) + origin};
}
} // namespace boarder
