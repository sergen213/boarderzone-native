#pragma once

#include <glm/glm.hpp>
#include <array>
#include <optional>

namespace surrender { struct Mesh; }

namespace boarder {
class RiderDetail {
public:
    void add(const surrender::Mesh& mesh, float uniform_scale, float pixels);
    // Index in registration order, or no skin beyond the last switch distance.
    std::optional<unsigned> select(float projection_pixels, glm::vec3 rider, glm::vec3 eye) const;

private:
    struct Level { float radius, pixels; };
    std::array<Level, 5> levels{};
    unsigned count = 0;
};
} // namespace boarder
