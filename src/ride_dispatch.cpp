#include "ride_dispatch.hpp"
#include "rider_config.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace boarder {
RideDispatchTuning read_ride_dispatch_tuning(const RiderConfig& config) {
    const auto& general = config.general;
    return {number(general, "on_air_height_limit", 3), number(general, "stance_change_speed_limit", 4),
            number(general, "stance_min_change_time", 2), number(general, "fall_end_speed", .5f),
            number(general, "fall_wait_time", 2.5f), number(general, "trick_break_ang_momentum_scale", .3f)};
}

namespace {
void queue_reaction(RideDispatch& control, const RockReaction& reaction) {
    control.pending_state = 2;
    control.recovery_state = reaction.recovery_state;
    control.direction = reaction.direction;
}
} // namespace

void RideDispatch::hit_by_rider(DownhillState& rider, const DownhillSettings& settings, glm::vec3 impulse) {
    // G 10083bd0: the momentum change is real even during a fall. Only
    // the tumble test sees twice the body-local change in velocity.
    apply_ride_impulse(rider.body, rider.velocity, impulse, {});
    const auto change = glm::vec3(glm::dvec3(impulse) * (1.0 / settings.forces.mass));
    const auto local = ride_local_vector(rider.body.rotation, change);
    GroundControls controls{};
    controls.state = state;
    controls.falling = falling;
    if (auto reaction = rate_ride_impact(local * 2.f, settings.impulse, controls, reversed, pending_state)) {
        queue_reaction(*this, *reaction);
        falling = controls.falling;
    }
}

void RideDispatch::accept(const DownhillResult& result) {
    // G 10096f60, 100970b0. A subsequent upper-body fall can supersede a
    // queued tumble, but cannot interrupt an impact already marked falling.
    if (result.reaction) queue_reaction(*this, *result.reaction);
    if (result.response.started_fall) pending_state = 11;
    falling = result.falling;
}

void RideDispatch::reset() {
    // G 1008519f passes the current stance to the initializer. The spin
    // and flip offsets are not cleared until the next state-1 dispatch.
    RideDispatch fresh;
    fresh.reversed = reversed;
    fresh.first_offset = first_offset;
    fresh.second_offset = second_offset;
    *this = fresh;
}

void break_ride_trick(RideBody& body, const RideDispatchTuning& tuning) {
    // G 1009de10 leaves the cached angular velocity unchanged.
    body.angular_momentum *= tuning.trick_break_ang_momentum_scale;
}

namespace {
constexpr float tick = .01f;

bool change_stance(RideDispatch& control, const RideDispatchTuning& tuning, const DownhillState& downhill) {
    // G 10096d00: project +37c onto the third column saved at G 1009baa7.
    if (control.stance_seconds < tuning.stance_min_change_time) return false;
    const auto& r = downhill.body.rotation;
    const auto& v = downhill.motion.published_velocity;
    const double forward = double(r[8]) * v.z + double(r[5]) * v.y + double(r[2]) * v.x;
    if ((control.reversed ? -forward : forward) >= -tuning.stance_change_speed_limit) return false;
    control.stance_seconds = 0;
    control.reversed = !control.reversed;
    return true;
}

float charge_axis(float previous, float axis, float step) {
    // G 10096592 and 100d2eb0: approach the actual deflection, but
    // reset immediately on neutral rather than ramping back to zero.
    if (std::abs(axis) <= .2f) return 0;
    const double difference = double(axis) - previous;
    if (std::abs(difference) <= step) return axis;
    return previous + (difference > 0 ? step : -step);
}

int air_gesture(const RideInputState& keys) {
    // G 100970d0 divides the circle into eight sectors centred on +X,
    // progressing toward +Y. All devices supply axes through vtable +1c;
    // only the keyboard is restricted to the nine exact table entries.
    constexpr int sector[3][3] = {{6, 7, 8}, {5, 0, 1}, {4, 3, 2}};
    int direction;
    if (keys.joystick || keys.mouse) {
        const double x = keys.horizontal, y = keys.longitudinal;
        if (x * x + y * y < .04f) return 0;
        // The offset and divisor are doubles, but the wrap subtracts a float.
        constexpr double circle = 6.28318530718;
        double angle = std::atan2(y, x) + circle * 1.0625;
        if (angle > circle) angle -= float(circle);
        direction = 1 + std::min(7, int(angle * 8 * (1 / circle)));
    } else {
        direction = sector[int(keys.longitudinal) + 1][int(keys.horizontal) + 1];
    }
    return direction && keys.trick ? direction + 8 : direction;
}
} // namespace

RideDispatchFrame dispatch_ride(RideDispatch& control, const RideDispatchTuning& tuning,
                                const DownhillSettings& settings, const DownhillState& downhill,
                                const RideInputState& keys, int animation_state, bool balance_ready) {
    auto& state = control.state;
    auto& charge = control.charge;
    const int old_state = state;
    const float seconds = control.state_seconds;
    const auto& motion = downhill.motion;
    const bool airborne = motion.no_contact;
    const bool high = airborne && motion.clearance > tuning.on_air_height_limit;
    bool reset = false, damp = false;
    if (control.fall_seconds != 0) control.fall_seconds += tick;

    // G 10096216: neither half of a stance change may be interrupted.
    if (control.pending_state != 12 && state != 9 && animation_state != 9) {
        state = control.pending_state;
        control.pending_state = 12;
    }
    const int entry = state;
    const bool synced = state == animation_state;
    JumpInput jump_input = JumpInput::deferred;
    switch (state) {
    case 1: // Riding: clearing the axes precedes the animation gate.
        control.first_offset = control.second_offset = 0;
        charge.load_time = charge.load_fraction = 0;
        charge.charging = false;
        charge.release = JumpRelease::none;
        if (!synced) break;
        if (high) state = 7;
        else if (change_stance(control, tuning, downhill)) state = 9;
        else if (keys.jump && !airborne) {
            control.charge_air_seconds = 0;
            jump_input = JumpInput::held;
            state = 3;
        } else if (can_start_push(settings.impulse, motion.speed, airborne, keys.crouch, false)) state = 10;
        break;
    case 2: // Impact animation, followed by recovery or a fall.
        if (synced) {
            state = control.recovery_state;
            control.direction = 4;
        }
        break;
    case 3: { // Wait for the charge pose, even if the key was released earlier.
        if (!synced) break;
        control.charge_air_seconds = airborne ? control.charge_air_seconds + tick : 0;
        // G 100965b2 reads device +18. Mouse (B 0040f49c) shares the
        // keyboard rate (0040e1c8), not the joystick rate (0040efc6).
        const float step = keys.joystick ? .011f : .01f;
        control.first_offset = charge_axis(control.first_offset, keys.horizontal, step);
        control.second_offset = charge_axis(control.second_offset, control.reversed ? keys.longitudinal : -keys.longitudinal,
                                            step);
        jump_input = keys.jump ? JumpInput::held : JumpInput::released;
        if (!keys.jump) charge.move_time = 0;
        else if (control.charge_air_seconds > .35f && motion.clearance > 1.4f) state = 7;
        break;
    }
    case 4: // Tap: steering can request a landing before ground contact.
        if (!synced) break;
        if (std::abs(keys.steering) > .15f) state = 8;
        else if (high) state = 7;
        else if (!airborne) state = 1;
        break;
    case 5: // Charged takeoff.
        control.trick = air_gesture(keys);
        if (!synced) break;
        if (airborne) state = 6;
        else if (seconds > .5f) state = 1;
        break;
    case 6: // Air trick. Jump breaks it only before landing readiness.
        control.trick = air_gesture(keys);
        if (synced && (balance_ready || keys.jump)) {
            state = 8;
            damp = !balance_ready;
        }
        break;
    case 7: // Natural flight.
        if (synced && (balance_ready || std::abs(keys.steering) > .15f)) state = 8;
        break;
    case 8: // Landing.
        if (synced && !airborne) state = change_stance(control, tuning, downhill) ? 9 : 1;
        break;
    case 9:
        if (synced) state = 1;
        break;
    case 10:
        if (release_ride_push(seconds, animation_state)) state = 1;
        break;
    case 11:
        // G 10095fe9 and 10096a60: once started the clock runs even above
        // the speed limit. Slow ticks additionally advance it by .0001f.
        if (synced) {
            if (motion.speed < tuning.fall_end_speed) control.fall_seconds += .0001f;
            if (control.fall_seconds > tuning.fall_wait_time) {
                control.reset();
                reset = true;
            }
        }
        break;
    default: throw std::logic_error("Invalid downhill control state");
    }

    // G 10096bb9: movement advances independently of animation sync, even
    // on the release tick. The pulse tick is still part of the move.
    const float pulse = charge.step(settings.finish.jump, jump_input);
    if (jump_input == JumpInput::released) {
        state = static_cast<int>(charge.release);
        if (charge.release == JumpRelease::short_tap) control.first_offset = control.second_offset = 0;
    }
    control.stance_seconds += tick;
    if (state == old_state) control.state_seconds += tick;
    else {
        control.previous_state = old_state;
        control.state_seconds = control.fall_seconds = 0;
    }
    const float pitch = control.reversed ? -keys.longitudinal : keys.longitudinal;
    const RideJump jump{charge.pending > 0 || pulse > 0, pulse, control.first_offset, control.second_offset};
    return {entry, state, control.pending_state, animation_state, seconds, control.first_offset, control.second_offset,
            pitch, control.reversed, control.falling, jump, reset, damp};
}
} // namespace boarder
