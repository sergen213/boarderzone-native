#include "ride_finish.hpp"
#include "contact_response.hpp"
#include "halfpipe.hpp"
#include "trick_tracker.hpp"
#include "rider_config.hpp"

#include <cmath>
#include <stdexcept>

namespace boarder {
namespace {
float magnitude(glm::vec3 v) {
    const float squared = float(double(v.z) * v.z + double(v.y) * v.y + double(v.x) * v.x);
    return std::sqrt(squared);
}

void move_jump(RideBody& body, RideVelocity& velocity, glm::vec3& previous_position,
               const RideFinishTuning& tuning, RideJump jump, glm::vec3 smoothed_acceleration,
               const RideEvent& event) {
    const auto& rotation = body.rotation;
    const glm::vec3 down(rotation[1], rotation[4], rotation[7]);
    // G 1009b49e: displace BOTH poses every move tick, even without an
    // impulse. Only the current X addition retains the unrounded product.
    const float distance = float(tuning.move_up / (double(tuning.jump.move_time) * 100));
    const glm::vec3 shift = -down * distance;
    body.position.x = float(body.position.x - double(down.x) * distance);
    body.position.y += shift.y;
    body.position.z += shift.z;
    previous_position += shift;
    // G 1009b595: only an ordered, strictly positive pulse transfers
    // momentum and starts a judged jump. Lift alone does neither.
    if (!(jump.pulse > 0)) return;

    // G 1009770d / 100d2f00 maps projected acceleration 0..8 to 1..0.2.
    const JumpContact load{down, smoothed_acceleration, -.1f, .2f, 1.f, 1.f};
    apply_ride_impulse(body, velocity, jump_impulse(tuning.jump, jump.pulse, load), glm::vec3(0));

    // G 10016170 stores the two impulses separately. The last angular
    // velocity is published BEFORE limiting momentum for the next tick.
    if (jump.spin != 0 || jump.flip != 0) {
        const glm::vec3 right(rotation[0], rotation[3], rotation[6]);
        const double spin = double(jump.spin) * tuning.spin_scale * tuning.mass;
        const double flip = double(jump.flip) * tuning.flip_scale * tuning.mass;
        body.angular_momentum += glm::vec3(glm::dvec3(down) * spin);
        body.angular_momentum += glm::vec3(glm::dvec3(right) * flip);
        velocity.angular = angular_velocity(body);
    }
    limit_ride_angular_momentum(body, tuning.mass);

    // G 1009b825..9f: the judge sees post-impulse travel and the basis
    // before orthogonalization. The pipe forecast also runs without a judge.
    const auto launch = event.pipe ? event.pipe->takeoff(body.position) : PipeLaunch{};
    if (event.tricks) {
        // G 1009b84d/855 round the Z and Y products at takeoff; X stays wide.
        // The landing projection instead rounds X and Y.
        const float z = rotation[8] * velocity.linear.z;
        const float y = rotation[5] * velocity.linear.y;
        const float forward = float(double(rotation[2]) * velocity.linear.x + y + z);
        event.tricks->takeoff(launch.side, event.reversed, rotation, jump.flip, forward, launch.normal);
    }
}
} // namespace

float forward_projection(const RideBasis& rotation, glm::vec3 velocity) {
    return float(double(rotation[8]) * velocity.z + rotation[5] * velocity.y + rotation[2] * velocity.x);
}

RideFinishTuning read_ride_finish_tuning(const RiderConfig& config) {
    const auto& general = config.general;
    const auto jump = read_jump_tuning(general, config.player);
    if (jump.move_time == 0) throw std::runtime_error("jump_move_time_len must be positive for jump motion");
    return {jump, config.mass, rider_number(general, "jump_move_up", .3f),
            rider_number(general, "spin_scale", 1), rider_number(general, "flip_scale", 2.5f)};
}

void finish_ride(RideBody& body, RideVelocity& velocity, glm::vec3& previous_position, RideFinish& state,
                 const HeightField& terrain, const BoardContact& contact, const RideFinishTuning& tuning,
                 RideJump jump, RideEvent event) {
    if (jump.moving)
        move_jump(body, velocity, previous_position, tuning, jump, state.smoothed_acceleration, event);
    finalize_ride_rotation(body.rotation);

    // G 1009b923/932 spill the X and Y products; Z stays in the register.
    // The feedback vector uses the post-impulse sample.
    const auto a = velocity.acceleration;
    state.acceleration = magnitude(a);
    const float x = body.rotation[1] * a.x;
    const float y = body.rotation[4] * a.y;
    const double projection = double(body.rotation[7]) * a.z + y + x;
    state.support_force = float(-projection * tuning.mass);
    constexpr float keep = .98f;
    state.smoothed_acceleration = glm::vec3(glm::dvec3(state.smoothed_acceleration) * double(keep) +
                                           glm::dvec3(a) * double(1.f - keep));

    // G 1009b99d: 10084f90 exposes this sample, not a reconstruction
    // from capped angular momentum and the now orthogonal basis.
    state.published_angular_velocity = velocity.angular;
    state.previous_clearance = state.clearance;
    state.clearance = float(ride_surface_height(terrain, body.position.x, body.position.z) - body.position.y);
    state.speed = magnitude(velocity.linear);
    // G 1009ba37: publish after the jump impulse. AI braking can change
    // the live velocity (+208) before the next control dispatch.
    state.published_velocity = velocity.linear;
    state.no_contact = contact.no_contact;
    if (event.pipe) event.pipe->save_motion(velocity);
    if (event.tricks) event.tricks->air(state.clearance, body.rotation, state.published_angular_velocity);
}
} // namespace boarder
