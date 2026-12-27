#include "movement.hpp"
#include <algorithm>
#include <cmath>

namespace boarder {
void RideInputState::poll(RideActions keys) {
    if (keys.mouse) {
        // B 0040f33a: these are the counters sampled AFTER jump recentering.
        // Only the pitch/gesture axes have a dead zone in ordinary riding.
        const float x = (keys.mouse->x - 512) / 512.f;
        const float y = (keys.mouse->y - 512) / 512.f;
        horizontal = std::abs(x) < .1f ? 0.f : x;
        longitudinal = -(std::abs(y) < .1f ? 0.f : y);
        push = crouch = longitudinal > .2f;
        cant = trick = false;
        jump = keys.jump;
        joystick = false;
        mouse = true;
        steering = x;
        if (jump) {
            // B 0040f3b2: subtract the signed threshold before scaling,
            // with no float store between the two x87 instructions.
            steering = std::abs(x) < .2f ? 0.f : float((double(x) - (x < 0 ? -.2f : .2f)) * 1.2f);
        }
        return;
    }
    if (keys.stick) {
        // B/E 0040e9c0: steering uses the unscaled sample, while pitch and
        // trick inputs saturate at 80% deflection. Forward is positive here.
        const auto axis = [](int value) { return value / (value < 0 ? 32768.f : 32767.f); };
        const float x = axis(keys.stick->x), forward = -axis(keys.stick->y);
        horizontal = std::clamp(x * 1.25f, -1.f, 1.f);
        longitudinal = std::clamp(forward * 1.25f, -1.f, 1.f);
        push = crouch = forward > .2f;
        cant = trick = keys.cant;
        jump = keys.jump;
        joystick = true;
        mouse = false;
        if (jump) {
            const double excess = std::max(0., std::abs(double(x)) - .8f);
            steering = float(excess * (x > 0 ? 1.1f : -1.1f));
        } else {
            steering = float((1. + std::max(0.f, -forward)) * .5 * x);
        }
        return;
    }
    // The keyboard filter belongs to a different input device.
    if (joystick || mouse) {
        steering = 0;
        joystick = mouse = false;
    }
    // B 0040e1f0: right overrides left for steering, but not the raw axis.
    const int direction = keys.right ? 1 : keys.left ? -1 : 0;
    const float strength = keys.jump ? (keys.cant ? .3f : 0.f) : (keys.cant ? 1.f : .5f);
    const float target = direction * strength;
    const double difference = double(target) - steering;
    if (std::abs(difference) <= .03f) steering = target;
    else steering += difference > 0 ? .03f : -.03f;
    horizontal = keys.left ? -1 : keys.right ? 1 : 0;
    longitudinal = keys.backward ? -1 : keys.forward ? 1 : 0;
    push = crouch = longitudinal > 0;
    cant = keys.cant;
    trick = keys.trick;
    jump = keys.jump;
}

RideInputState RideInputState::finish_turn() const {
    // G 100855cf arms a separate -1 turn. G 10096275..10096357,
    // 10096751 and 10096c06 ignore squat, push, jump and cant.
    // G 10097160 also skips the alternate grab bank. The raw axes
    // still drive pitch, charge offsets and the direction of a grab.
    auto result = *this;
    result.steering = -1;
    result.push = result.crouch = result.jump = result.cant = result.trick = false;
    return result;
}

// The reference runs x87 at 53-bit precision, storing float intermediates at
// each HTL call boundary. Ordinary float matrix products round too early.
RideBasis multiply_ride_basis(const RideBasis& left, const RideBasis& right, bool transpose_right) {
    // HTL 10006aa0 and 10006d40 unroll each product differently.
    // The last term matters when the other two nearly cancel.
    constexpr int standard_last[9] = {1, 1, 0, 1, 2, 2, 0, 1, 1};
    constexpr int transpose_last[9] = {1, 1, 0, 0, 0, 1, 0, 0, 2};
    RideBasis product;
    for (int row = 0; row < 3; ++row) {
        for (int column = 0; column < 3; ++column) {
            const auto term = [&](int k) {
                return double(left[3 * row + k]) * right[transpose_right ? 3 * column + k : 3 * k + column];
            };
            const int output = 3 * row + column;
            const int last = transpose_right ? transpose_last[output] : standard_last[output];
            product[output] = float(term((last + 1) % 3) + term((last + 2) % 3) + term(last));
        }
    }
    return product;
}

glm::vec3 angular_velocity(const RideBody& body) {
    const auto local = multiply_ride_basis(body.rotation, body.inverse_inertia);
    const auto world = multiply_ride_basis(local, body.rotation, true);
    return ride_world_vector(world, body.angular_momentum);
}

glm::vec3 ride_world_vector(const RideBasis& rotation, glm::vec3 vector) {
    // HTL 100058f0 sums Z+Y first for X, but Z+X for the other rows.
    glm::vec3 result;
    for (int row = 0; row < 3; ++row) {
        const double x = double(rotation[row * 3]) * vector.x;
        const double y = double(rotation[row * 3 + 1]) * vector.y;
        const double z = double(rotation[row * 3 + 2]) * vector.z;
        result[row] = float(row == 0 ? z + y + x : z + x + y);
    }
    return result;
}

glm::vec3 ride_local_vector(const RideBasis& rotation, glm::vec3 vector) {
    // HTL 10005950 multiplies a row vector by the rotation matrix.
    glm::vec3 local;
    for (int axis = 0; axis < 3; ++axis) {
        const auto term = [&](int k) { return double(vector[k]) * rotation[3 * k + axis]; };
        local[axis] = float(axis == 0 ? term(2) + term(1) + term(0) : term(0) + term(2) + term(1));
    }
    return local;
}

void apply_ride_impulse(RideBody& body, RideVelocity& velocity, glm::vec3 impulse, glm::vec3 local_offset) {
    const auto local = ride_local_vector(body.rotation, impulse);
    for (int axis = 0; axis < 3; ++axis) {
        const int j = (axis + 1) % 3, k = (axis + 2) % 3;
        body.angular_momentum[axis] += float(double(local_offset[j]) * local[k] - double(local_offset[k]) * local[j]);
        velocity.acceleration[axis] = float(double(impulse[axis]) * body.inverse_mass + velocity.acceleration[axis]);
    }
    body.momentum += impulse;
    velocity.linear = body.momentum * body.inverse_mass;
    velocity.angular = angular_velocity(body);
}

glm::vec3 gravity_force(float mass) {
    return {0, mass * 9.81f, 0};
}

RideVelocity integrate_body(RideBody& body, std::span<const glm::vec3> forces, float seconds) {
    // The third accumulator spills to a float on every iteration (G 1001599d).
    double x = 0, y = 0;
    float z = 0;
    for (const auto& force : forces) {
        x += force.x;
        y += force.y;
        z += force.z;
    }
    const glm::vec3 total(float(x), float(y), z);
    RideVelocity velocity;
    for (int axis = 0; axis < 3; ++axis) {
        body.momentum[axis] = float(double(total[axis]) * seconds + body.momentum[axis]);
        velocity.linear[axis] = body.momentum[axis] * body.inverse_mass;
        body.position[axis] = float(double(velocity.linear[axis]) * seconds + body.position[axis]);
    }
    velocity.angular = angular_velocity(body);
    velocity.acceleration = total * body.inverse_mass;
    const auto w = velocity.angular;
    const auto rate = multiply_ride_basis({0, -w.z, w.y, w.z, 0, -w.x, -w.y, w.x, 0}, body.rotation);
    for (std::size_t i = 0; i < rate.size(); ++i) {
        const float delta = rate[i] * seconds;
        body.rotation[i] += delta;
    }
    return velocity;
}
} // namespace boarder
