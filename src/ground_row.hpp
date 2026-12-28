#pragma once

#include "installation.hpp"
#include <glm/vec3.hpp>
#include <span>

namespace boarder {
struct GroundSample {
    float height;
    glm::vec3 normal;
};

// With a nonempty control grid, X aligned to eight world units, and positive
// stride, sample the visible strip rather than the collision surface. A request
// repeats its origin on each 256-sample batch; quarter-cell tails depend on batch size.
// Fractional strides other than a half or quarter cell leave interior slots untouched.
void sample_ground_row(const HeightField& grid, int x, int stride, int z,
                       std::span<GroundSample> output);
} // namespace boarder
