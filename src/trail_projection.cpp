#include "trail_projection.hpp"
#include "ride_forces.hpp"
#include "ride_surface.hpp"
#include "snow_contact.hpp"

#include <algorithm>

namespace boarder {
namespace {
glm::vec3 scaled(glm::vec3 vector, double scale) {
    return glm::vec3(glm::dvec3(vector) * scale);
}

double inverse_length(glm::vec3 vector) {
    return ride_inverse_root(float((double(vector.z) * vector.z + double(vector.y) * vector.y) +
                                   double(vector.x) * vector.x));
}

glm::vec3 trail_center(const HeightField& grid, glm::vec3 first, const glm::vec3* second) {
    // G 1004f061–1004f1dc first tests absolute terrain elevations, not
    // either skin point's clearance. On a sign change trace from the second.
    if (!second || ride_surface_height(grid, first.x, first.z) >= 0) return first;
    if (ride_surface_height(grid, second->x, second->z) < 0) return *second;

    const double dy = double(first.y) - second->y;
    const glm::vec3 delta{first.x - second->x, float(dy), first.z - second->z};
    // G 1004f0ec–1004f162 keeps Y's difference live but stores X squared.
    const float squared = float((double(delta.z) * delta.z + dy * dy) + float(double(delta.x) * delta.x));
    return trace_ride_surface(grid, *second, scaled(delta, ride_inverse_root(squared)), .3f, 1.f, .01f);
}
} // namespace

void project_trail(TrailProjection& projection, const std::array<glm::vec3, 3>& committed,
                   const HeightField& grid, const SnowCover& cover, float width,
                   glm::vec3 first, const glm::vec3* second) {
    const glm::vec3 center = trail_center(grid, first, second);
    if (center.x == committed[1].x && center.z == committed[1].z) {
        projection.points = committed;
        return;
    }

    auto travel = center - committed[1];
    if (travel == glm::vec3(0)) travel.z = 1;
    projection.direction = scaled(travel, inverse_length(travel));
    // G 1004ff16 crosses travel with world up (0,-1,0). The first
    // half-width is stored per component before applying the material scale.
    const glm::vec3 lateral{projection.direction.z, 0, -projection.direction.x};
    const auto half = scaled(lateral, inverse_length(lateral) * (double(width) * .5));
    const auto offset = scaled(half, cover.filtered_trail_width(center.x, center.z) * .5);
    projection.points = {center - offset, center, center + offset};
    for (unsigned i = 0; i < projection.points.size(); ++i) {
        auto& lane = projection.points[i];
        const float height = float(ride_surface_height(grid, lane.x, lane.z));
        // G 100500dd–10050145: a point already in the snow has zero gap.
        projection.gaps[i] = std::max(height - lane.y, 0.f);
        lane.y = height;
    }
}
} // namespace boarder
