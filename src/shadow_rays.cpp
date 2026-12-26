#include "shadow_bake.hpp"
#include "ride_forces.hpp"
#include "ride_surface.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace boarder {
namespace {
constexpr unsigned ray_length = 250;
constexpr unsigned launch_rows = 2048;
} // namespace

ShadowBake::ShadowBake(const HeightField& grid, glm::vec3 towards_sun, unsigned width, unsigned height,
                       std::span<std::uint8_t> depth)
    : grid_(grid), width_(width), height_(height), depth_(depth) {
    if (!width || !height || std::uint64_t(width) * height != depth.size() ||
        !grid.columns || !grid.rows || std::uint64_t(grid.columns) * grid.rows != grid.heights.size() ||
        !(grid.spacing > 0 && std::isfinite(grid.spacing)))
        throw std::runtime_error("Invalid terrain or shadow buffer dimensions");

    // G 10047dc4..10047e2c passes the rounded squared length to HTL's
    // inverse root. G 1004a8c0 casts away from this stored sun direction.
    const auto squared = float(double(towards_sun.z) * towards_sun.z + double(towards_sun.y) * towards_sun.y +
                               double(towards_sun.x) * towards_sun.x);
    if (!std::isfinite(squared) || squared < 2 * std::numeric_limits<float>::min())
        throw std::runtime_error("Invalid shadow sun direction");
    step_ = glm::vec3(glm::dvec3(towards_sun) * -ride_inverse_root(squared));
}

void ShadowBake::ray(glm::vec3 point) {
    for (unsigned step = 0; step < ray_length; ++step) {
        if (!remaining_steps_) throw std::runtime_error("Ground shadow ray budget exceeded");
        --remaining_steps_;
        point += step_;
        const float column = std::nearbyint(point.x * .5f);
        const float row = std::nearbyint(point.z * .5f);
        if (!(column >= 0 && column < width_ && row >= 0 && row < height_)) {
            // A caster may start outside the map. Stop only if the ray
            // cannot enter it from this side.
            if ((column < 0 && step_.x <= 0) || (column >= width_ && step_.x >= 0) ||
                (row < 0 && step_.z <= 0) || (row >= height_ && step_.z >= 0)) return;
            continue;
        }
        // Up is negative Y. The comparison uses the unrounded spline
        // result, and equality still casts a shadow. G 1004a9f9 overwrites
        // the preceding clearance calculation with full depth.
        if (ride_surface_height(grid_, point.x, point.z) < point.y) return;
        depth_[std::size_t(row) * width_ + unsigned(column)] = 255;
        if (step_.x == 0 && step_.z == 0) return;
    }
}

void ShadowBake::terrain() {
    // G 1004ac79 launches at one-metre intervals, not at shadow texel
    // centres. Beyond the last row only rays travelling back can enter,
    // and even a horizontal ray can cover at most 250 metres.
    const unsigned rows = std::min(launch_rows, 2 * std::min(height_, launch_rows / 2) +
                                               (step_.z < 0 ? ray_length : 0));
    for (unsigned z = 0; z < rows; ++z) {
        for (unsigned x = 0; x < width_; ++x) {
            const float y = float(ride_surface_height(grid_, float(x), float(z)));
            ray({float(x), y, float(z)});
        }
    }
}
} // namespace boarder
