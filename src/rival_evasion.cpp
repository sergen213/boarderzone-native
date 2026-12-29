#include "rival.hpp"

#include <algorithm>
#include <cmath>

namespace boarder {
namespace {
double speed_squared(glm::vec3 velocity) {
    return double(velocity.x) * velocity.x + double(velocity.y) * velocity.y +
           double(velocity.z) * velocity.z;
}

double project(glm::vec3 delta, glm::vec3 axis) {
    return double(delta.x) * axis.x + double(delta.z) * axis.z + double(delta.y) * axis.y;
}
} // namespace

// G 1012bd00. The human and AI lists use the same correction, in that order.
float evade_rivals(const RivalFrame& rider, std::span<const RivalFrame> others, float steering,
                   const EvasionTuning& tuning, bool& simplify) {
    const float own_speed_sq = float(speed_squared(rider.velocity));
    for (const auto& other : others) {
        // Only X is stored back to float before the distance calculation.
        const float x = other.position.x - rider.position.x;
        const double y = double(other.position.y) - rider.position.y;
        const double z = double(other.position.z) - rider.position.z;
        const float distance_sq = float(double(x) * x + z * z + y * y);
        if (distance_sq >= tuning.range_sq || distance_sq <= tuning.too_short_sq) continue;

        const glm::vec3 delta{x, float(y), float(z)};
        if (distance_sq >= tuning.short_sq) {
            const bool faster = speed_squared(other.velocity) > own_speed_sq;
            const bool ahead = project(delta, rider.forward) > 0;
            if (faster == ahead) continue;
        }

        // The shared vector helper (HTL 10002150) rounds each component
        // after the scale and add, not between them.
        const glm::vec3 predicted(glm::dvec3(delta) + glm::dvec3(other.velocity) * .5);
        // The original reuses short_sq as a linear forward threshold here,
        // but attenuates by current distance.
        const bool add = project(predicted, rider.right) < 0 &&
                         project(predicted, rider.forward) > tuning.short_sq;
        const double correction = std::exp(-double(tuning.curve_modifier) * distance_sq) *
                                  rider.speed * tuning.factor;
        steering = float(add ? steering + correction : steering - correction);
        simplify = false;
    }
    // G 1012c22c..254 / EU 1012c18c..1b4: opposing passes can cancel
    // even beyond full lock. An unordered turn reaches the lower stop.
    return std::isnan(steering) ? -1.f : std::clamp(steering, -1.f, 1.f);
}
} // namespace boarder
