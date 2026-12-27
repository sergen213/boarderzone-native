#include "dust_probe.hpp"
#include "ride_forces.hpp"
#include "trajectory.hpp"

#include <cmath>
#include <numbers>

namespace boarder {
unsigned BoardSlip::quadrant() const {
    // G 1008ecb0 stores the transverse result, then tests the live forward
    // cosine. Either zero leaves the original corner order intact.
    const float across = float(lateral);
    if (across == 0 || forward == 0) return 0;
    if (across < 0) return forward < 0 ? 2 : 3;
    return forward < 0 ? 1 : 0;
}

BoardSlip board_slip(const HeightField& grid, const TrackPoint& body, glm::vec3 velocity, glm::vec3 board_axis) {
    const auto plane = board_slip_plane(&grid, {body.x, body.y, body.z}, velocity, &board_axis);
    return {plane->forward(), plane->lateral()};
}

DustSource dust_probe(const HeightField& grid, glm::vec3 origin, glm::vec3 velocity,
                      const glm::mat3& orientation, glm::vec2 board_half_extent, BoardSlip slip) {
    const glm::vec3 direction = orientation[2]; // G 100805d0 / 10085040
    // G 10117354 / EU 101172b4 tests the live sign but feeds the stored
    // cosine to _CIacos. The angle spills again before the cant scale.
    const bool reverse = slip.forward < 0;
    const float cosine = std::abs(float(slip.forward));
    const float angle = float(std::acos(double(cosine)));
    const float cant = (slip.lateral < 0 ? -angle : angle) * (2.f / std::numbers::pi_v<float>);

    // G 1008ecb0 / 1008f470 select one long edge. Exactly broadside
    // leaves the original quadrant at zero, even for negative lateral slip.
    const bool negative_edge = slip.quadrant() >= 2;
    const double x = negative_edge ? -board_half_extent.x : board_half_extent.x;
    const double z = reverse ? board_half_extent.y : -board_half_extent.y;
    const auto edge = glm::dvec3(orientation[0]) * x;
    const auto end = glm::dvec3(direction) * z;
    const glm::vec3 trailing(edge + end + glm::dvec3(origin)), leading(edge - end + glm::dvec3(origin));
    const float fraction = (1.f - std::abs(cant)) * .5f;
    glm::vec3 position(glm::dvec3(trailing) + glm::dvec3(leading - trailing) * double(fraction));
    position.y = float(ride_surface_height(grid, position.x, position.z));

    // G 101174a2: the launch frame uses a second normal at the projected edge.
    const auto normal = ride_surface_normal(grid, position.x, position.z);
    const glm::dvec3 axis(direction), up(normal);
    const glm::vec3 cross(cant > 0 ? glm::cross(axis, up) : glm::cross(up, axis));
    const glm::dvec3 side(cross);
    // G 10117501 tests the stored XYZ sum for zero; 10117571 rebuilds
    // the squared length in reverse order for HTL's inverse root.
    const auto squares = side * side;
    const bool degenerate = float(squares.x + squares.y + squares.z) == 0;
    const auto unit = degenerate ? glm::vec3(1, 0, 0) :
        glm::vec3(side * ride_inverse_root(float(squares.z + squares.y + squares.x)));
    return {position, velocity, unit, direction, normal, 0, cant, reverse};
}
} // namespace boarder
