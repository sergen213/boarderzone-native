#include "dust_probe.hpp"
#include "ride_forces.hpp"
#include "trajectory.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace boarder {
// G 1008efb0 / 1008ed40 project the board onto the plane spanned by travel
// and normal x travel. Travel itself need not be tangent to the terrain.
BoardSlip board_slip(const HeightField& grid, const TrackPoint& body, glm::vec3 velocity, glm::vec3 board_axis) {
    const glm::dvec3 direction(board_axis);
    const glm::dvec3 travel(travel_direction(velocity));
    const double along_squared = glm::dot(travel, travel);
    if (along_squared == 0) return {1, 1};
    const glm::dvec3 normal(ride_surface_normal(grid, body.x, body.z));
    const glm::dvec3 lateral(glm::vec3(glm::cross(normal, travel)));
    const float across_squared = float(glm::dot(lateral, lateral));
    if (across_squared < std::numeric_limits<float>::epsilon()) return {1, 1};

    const auto projection = travel * (glm::dot(direction, travel) / along_squared) +
                            lateral * (glm::dot(direction, lateral) / across_squared);
    const glm::dvec3 projected{glm::vec3(projection)};
    const float squared = float(glm::dot(projected, projected));
    // Both original cosine clamps select -1 for an unordered quotient.
    if (squared == 0) return {-1, -1};
    const auto forward = glm::dot(projected, travel) / std::sqrt(squared * along_squared);
    const auto across = glm::dot(projected, lateral) / std::sqrt(double(squared) * across_squared);
    return {std::clamp(float(forward), -1.f, 1.f), std::clamp(float(across), -1.f, 1.f)};
}

DustSource dust_probe(const HeightField& grid, glm::vec3 origin, glm::vec3 velocity,
                      const glm::mat3& orientation, glm::vec2 board_half_extent, BoardSlip slip) {
    const glm::vec3 direction = orientation[2]; // G 100805d0 / 10085040
    const bool reverse = slip.forward < 0;
    const float angle = std::acos(std::abs(slip.forward));
    const float cant = (slip.lateral < 0 ? -angle : angle) * (2.f / std::numbers::pi_v<float>);

    // G 1008ecb0 / 1008f470 select one long edge. Exactly broadside
    // leaves the original quadrant at zero, even for negative lateral slip.
    const bool negative_edge = slip.lateral < 0 && slip.forward != 0;
    const double x = negative_edge ? -board_half_extent.x : board_half_extent.x;
    const double z = reverse ? board_half_extent.y : -board_half_extent.y;
    const auto edge = glm::dvec3(origin) + glm::dvec3(orientation[0]) * x;
    const auto end = glm::dvec3(direction) * z;
    const glm::vec3 trailing(edge + end), leading(edge - end);
    const float fraction = (1.f - std::abs(cant)) * .5f;
    glm::vec3 position(glm::dvec3(trailing) + glm::dvec3(leading - trailing) * double(fraction));
    position.y = float(ride_surface_height(grid, position.x, position.z));

    // G 101174a2: the launch frame uses a second normal at the projected edge.
    const auto normal = ride_surface_normal(grid, position.x, position.z);
    const glm::vec3 cross(glm::cross(glm::dvec3(direction), glm::dvec3(normal)));
    const glm::dvec3 side(cant > 0 ? cross : -cross);
    const float squared = float(glm::dot(side, side));
    const auto unit = squared == 0 ? glm::vec3(1, 0, 0) : glm::vec3(side * ride_inverse_root(squared));
    return {position, velocity, unit, direction, normal, 0, cant, reverse};
}
} // namespace boarder
