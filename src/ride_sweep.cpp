#include "ride_sweep.hpp"
#include "contact_response.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace boarder {
namespace {
double dot(glm::vec3 a, glm::vec3 b) {
    return double(a.z) * b.z + double(a.y) * b.y + double(a.x) * b.x;
}

double linear_speed(glm::vec3 velocity) {
    return std::sqrt(double(float(dot(velocity, velocity))));
}
} // namespace

const SweepHit* first_sweep_hit(glm::vec3 velocity, std::span<const SweepHit> solids) {
    float earliest = 1;
    const SweepHit* result = nullptr;
    for (const auto& hit : solids) {
        if (hit.fraction < earliest && dot(hit.normal, velocity) <= 0) {
            result = &hit;
            earliest = hit.fraction;
        }
    }
    return result;
}

SweepImpact sweep_impact(const RideBody& trial, glm::vec3 velocity, const SweepHit& hit, float mass) {
    const float squared = float(dot(hit.normal, hit.normal));
    if (!(squared > 0)) throw std::runtime_error("Missing sweep normal");
    const double inverse_length = ride_inverse_root(squared);
    // G 1009998b stores normalized Z without popping it, unlike X and Y.
    const float x = float(hit.normal.x * inverse_length), y = float(hit.normal.y * inverse_length);
    const double z = hit.normal.z * inverse_length;
    const double normal_speed = z * velocity.z + double(y) * velocity.y + double(x) * velocity.x;
    const double magnitude = (normal_speed - .5f) * mass * -1.1f;
    const glm::vec3 impulse{float(x * magnitude), float(y * magnitude), float(z * magnitude)};
    auto local = ride_local_vector(trial.rotation, impulse);
    for (int axis = 0; axis < 3; ++axis) local[axis] = float(double(local[axis]) / mass);
    return {impulse, local};
}

SweepResult reintegrate_sweep(RideBody& body, RideVelocity& velocity, RideBody& previous,
                              const SweepHit& hit, glm::vec3 impulse, const GroundControls& controls,
                              std::span<const glm::vec3> forces, float mass) {
    // G 10015810 restores position, rotation and momenta but not the trial
    // velocity. For an immediate collision, damping still uses the trial speed.
    body = previous;
    constexpr float tick = .01f;
    const float advance = std::max(0.f, float(double(hit.fraction) * tick - .003f));
    if (advance > 0) {
        velocity = integrate_body(body, forces, advance);
        limit_ride_angular_momentum(body, mass);
    }
    const float before = float(linear_speed(velocity.linear));
    auto lever = hit.local_offset * .2f;
    if (allows_direction(controls)) lever.y = 0;
    apply_ride_impulse(body, velocity, impulse, lever);
    limit_ride_angular_momentum(body, mass);
    const double after = linear_speed(velocity.linear);
    const double damping = std::min(1., (after == 0 ? .01f : after) / (before == 0 ? .01f : before));
    for (int axis = 0; axis < 3; ++axis) body.momentum[axis] = float(body.momentum[axis] * damping);
    previous = body;
    // G 10099d0d stores the residual without popping it before adding 2 ms.
    const float seconds = float(double(tick) - advance + .002f);
    velocity = integrate_body(body, forces, seconds);
    limit_ride_angular_momentum(body, mass);
    return {lever, seconds};
}
} // namespace boarder
