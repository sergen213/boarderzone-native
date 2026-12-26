#include "rider_impulse.hpp"
#include "ride_forces.hpp"

namespace boarder {
namespace {
using glm::dvec3;
using glm::vec3;

vec3 separation_axis(vec3 first, vec3 second) {
    // G 100026e2: x spills before squaring; y and z spill their squares
    // separately, computed from the still unrounded differences.
    const float x = first.x - second.x;
    const double y = double(first.y) - second.y, z = double(first.z) - second.z;
    const double xx = double(x) * x;
    const float yy = float(y * y), zz = float(z * z);
    if (xx + yy + zz <= 0) return {1, 0, 0};
    const double inverse = ride_inverse_root(float(double(zz) + yy + xx));
    return vec3(dvec3(x, float(y), float(z)) * inverse);
}
} // namespace

std::optional<RiderImpulses> rider_impulses(vec3 first_position, vec3 second_position,
                                           vec3 first_velocity, vec3 second_velocity,
                                           float first_mass, float second_mass) {
    const vec3 axis = separation_axis(first_position, second_position);
    // HTL 100053b0 returns the z,y,x sum without a float store before either comparison.
    const dvec3 relative = dvec3(first_velocity) - dvec3(second_velocity);
    const double speed = relative.z * axis.z + relative.y * axis.y + relative.x * axis.x;
    if (speed < 0) {
        // Only the first reciprocal is stored across the other model's mass query.
        const float change = float(.85f - speed * 1.07f);
        const float first_inverse = 1.f / first_mass;
        const float magnitude = float(change / (first_inverse + 1.0 / second_mass));
        const vec3 impulse = axis * magnitude;
        return RiderImpulses{impulse, -impulse};
    }
    if (speed >= .75f) return std::nullopt;

    // Slow separation adds the same speed to each rider, not equal momentum.
    return RiderImpulses{vec3(dvec3(axis) * (.75 * first_mass)), vec3(-dvec3(axis) * (.75 * second_mass))};
}
} // namespace boarder
