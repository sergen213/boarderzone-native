#include "remote_motion.hpp"
#include "ride_forces.hpp"
#include <algorithm>

namespace boarder {
namespace {
glm::vec3 estimate_velocity(glm::vec3 displacement, unsigned ticks) {
    const double rate = 1.0 / (double(ticks) * .01f);
    glm::vec3 velocity;
    for (int axis = 0; axis < 3; ++axis) velocity[axis] = float(displacement[axis] * rate);

    // G 1008335c compares before rounding the squared length for HTL Inv_Sqrt.
    const double x = double(velocity.x) * velocity.x;
    const double y = double(velocity.y) * velocity.y;
    const double z = double(velocity.z) * velocity.z;
    if (x + y + z > 1738.89f) {
        const double scale = 41.7f * ride_inverse_root(float(z + y + x));
        for (int axis = 0; axis < 3; ++axis) velocity[axis] = float(velocity[axis] * scale);
    }
    return velocity;
}
} // namespace

void RemoteMotion::receive(unsigned tick, glm::vec3 position) {
    // G 10083210 rejects older samples. Also ignore repeats: no elapsed time.
    if (sampled_) {
        if (tick <= newer_.tick) return;
        older_ = newer_;
        if (!ready()) clock_ = float(older_.tick);
        estimate_ = estimate_velocity(position - older_.position, tick - older_.tick);
    }
    newer_ = {tick, position};
    position_ = position;
    sampled_ = true;
}

void RemoteMotion::step() {
    if (!ready()) return;
    // G 10082ce0: tick zero skips the increment. Limit elapsed ticks from the
    // older sample, not the blend factor. Clock correction affects the next step.
    if (clock_ > 0) clock_ += 1;
    const double elapsed = std::clamp(double(clock_) - older_.tick, -30.0, 30.0);
    weight_ = float(elapsed / (newer_.tick - older_.tick));
    constexpr float retain = .998f;
    clock_ = float(double(clock_) * retain + (double(newer_.tick) + 1) * (1 - retain));

    // HTL 100058a0 rounds once per component, after adding both products.
    const float previous = 1 - weight_;
    for (int axis = 0; axis < 3; ++axis) {
        position_[axis] = float(double(previous) * older_.position[axis] + double(weight_) * newer_.position[axis]);
        velocity_[axis] = float(double(.1f) * estimate_[axis] + double(.9f) * velocity_[axis]);
    }
}
} // namespace boarder
