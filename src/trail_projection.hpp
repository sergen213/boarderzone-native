#pragma once

#include <array>
#include <glm/vec3.hpp>

namespace boarder {
struct HeightField;
struct SnowCover;

struct TrailProjection {
    std::array<glm::vec3, 3> points{};
    std::array<float, 3> gaps{};
    glm::vec3 direction{};
};

// Use the last committed row, not the most recent partial row. If the chosen
// center has not moved in X/Z, reuse the row and keep the cached gaps/direction.
void project_trail(TrailProjection& projection, const std::array<glm::vec3, 3>& committed,
                   const HeightField& grid, const SnowCover& cover, float width,
                   glm::vec3 first, const glm::vec3* second);
} // namespace boarder
