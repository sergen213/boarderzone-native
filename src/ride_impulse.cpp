#include "ride_impulse.hpp"
#include "contact_response.hpp"
#include "halfpipe.hpp"
#include "rider_config.hpp"

#include <algorithm>
#include <cmath>
#include <glm/geometric.hpp>
#include <limits>

namespace boarder {
RideImpulseTuning read_ride_impulse_tuning(const RiderConfig& config, float board_speed_scale) {
    const auto& general = config.general;
    // G 100982eb–10098342: both course types share the board multiplier.
    return {rider_reference_speed(general) * board_speed_scale, rider_number(general, "reference_speed_factor", .001f),
            rider_number(general, "halfpipe_reference_speed", 16) * board_speed_scale,
            rider_number(general, "halfpipe_reference_speed_factor", .002f),
            rider_number(general, "board_dir_scale_air", .7f),
            rider_number(general, "updown_dir_scale", 2.2f), rider_number(general, "turning_factor", .16f),
            rider_number(general, "start_push_speed_limit", 2.5f), rider_number(general, "start_push_impulse_speed", 4.5f),
            rider_number(general, "rock_fall_speed_limit", 8), rider_number(general, "rock_fall_speed_factor", .7f),
            rider_number(general, "fall_impulse_limit", 700), rider_number(general, "tumble_impulse_limit", 200)};
}

glm::vec3 rival_brake_impulse(glm::vec3 velocity, float mass, float brake) {
    // G 1009de87..de95: the x87 lower branch also rejects unordered requests.
    if (!(brake >= 0)) return glm::vec3(0);
    // G 1009deae..dfaf: unlike travel_direction, the brake tests the
    // length after storing both transverse squares, before rounding x².
    const double x = double(velocity.x) * velocity.x;
    const float y = velocity.y * velocity.y, z = velocity.z * velocity.z;
    if (x + z + y <= std::numeric_limits<float>::epsilon()) return glm::vec3(0);
    const double inverse = ride_inverse_root(float(double(y) + z + x));
    const glm::vec3 direction(-glm::dvec3(velocity) * inverse);
    return glm::vec3(glm::dvec3(direction) * (double(mass) * .01f * brake));
}

bool can_start_push(const RideImpulseTuning& tuning, float speed, bool airborne, bool input_button_5,
                    bool override_active) {
    return speed < tuning.start_push_speed_limit && !override_active && input_button_5 && !airborne;
}

bool release_ride_push(float state_seconds, int animation_state) {
    return animation_state == 10 && state_seconds > .5f;
}

std::optional<RockReaction> rate_ride_impact(glm::vec3 local, const RideImpulseTuning& tuning,
                                             GroundControls& controls, bool reversed, int pending_state) {
    if (controls.falling || controls.state == 2 || pending_state == 2) return std::nullopt;
    const float squared = float(glm::dot(glm::dvec3(local), glm::dvec3(local)));
    const double rating = std::sqrt(double(squared)) * 60;
    if (rating > tuning.fall_impulse_limit) controls.falling = true;
    else if (rating <= tuning.tumble_impulse_limit || controls.state != 1) return std::nullopt;

    const bool longitudinal = std::abs(local.x) < std::abs(local.z);
    const float component = longitudinal ? local.z : local.x;
    const bool positive = (reversed ? -component : component) > 0;
    return RockReaction{controls.falling ? 11 : 1, longitudinal ? (positive ? 1 : 0) : (positive ? 2 : 3)};
}

namespace {
using glm::dvec3;
using glm::vec3;

vec3 column(const RideBasis& rotation, int i) {
    return {rotation[i], rotation[i + 3], rotation[i + 6]};
}

std::optional<RockReaction> rock_impact(RideBody& body, RideVelocity& velocity, const RideImpulseTuning& tuning,
                                       float mass, GroundControls& controls, const RideImpulseInputs& inputs) {
    // G 10098890. The comparison spills the X/Y products but retains Z.
    if (inputs.airborne || inputs.player_fall <= .8f || inputs.speed <= tuning.rock_fall_speed_limit || controls.falling)
        return std::nullopt;
    const dvec3 transfer = dvec3(velocity.linear) * (-double(tuning.rock_fall_speed_factor) * mass);
    const vec3 impulse(transfer);
    const float x = impulse.x * impulse.x, y = impulse.y * impulse.y;
    const double z = transfer.z * transfer.z;
    if (z + y + x <= std::numeric_limits<float>::epsilon()) return std::nullopt;
    const double scale = ride_inverse_root(float(double(float(z)) + y + x)) * (tuning.fall_impulse_limit + 1.f);
    const auto reaction = rate_ride_impact(ride_local_vector(body.rotation, vec3(dvec3(impulse) * scale)),
                                           tuning, controls, inputs.reversed, inputs.pending_state);
    apply_ride_impulse(body, velocity, impulse, inputs.rock_offset);
    return reaction;
}

// G 10098a38 and 100161f0. Triggered by positive Y velocity even in air.
// Speed comes from velocity, direction from momentum, which need not agree.
void compensate_speed(RideBody& body, vec3 velocity, float mass, float reference_speed, double weight) {
    const dvec3 p(body.momentum);
    if (glm::dot(p, p) <= std::numeric_limits<float>::epsilon()) return;
    const dvec3 v(velocity);
    const float squared = float(v.z * v.z + v.y * v.y + v.x * v.x);
    const float magnitude = float(std::sqrt(double(squared)) * mass * (1 - weight) +
                                  double(reference_speed) * mass * weight);
    const float root_input = float(p.z * p.z + p.y * p.y + p.x * p.x);
    body.momentum = vec3(p * (ride_inverse_root(root_input) * magnitude));
}

// G 10097180. The line initialized at 10095da0 runs from (0,1) to (.5,0).
float air_control(const GroundControls& controls, bool cant) {
    if (!cant || controls.falling) return 0;
    if (controls.state != 6) return 1;
    const double offsets = std::abs(double(controls.first_offset)) + std::abs(double(controls.second_offset));
    return float(std::max(0., 1 - 2 * offsets));
}

void turn(RideBody& body, RideVelocity& velocity, RideImpulseState& state, const RideImpulseTuning& tuning,
          const RideForceTuning& forces, const GroundControls& controls, const RideImpulseInputs& inputs) {
    // G 10098c35 / 10099118. Falling suppresses air control, not the
    // grounded yaw target. The latter uses the rounded damping curve.
    double yaw;
    float pitch = 0;
    if (inputs.airborne) {
        const float control = air_control(controls, inputs.cant);
        yaw = double(tuning.board_dir_scale_air) * controls.steering * control;
        pitch = float(double(tuning.updown_dir_scale) * inputs.pitch * control);
    } else {
        yaw = double(controls.steering) * float(forces.damping(inputs.speed)) * forces.board_dir_scale;
    }
    // G 10098c76 / 10099183: spin decay depends on contact, not course type.
    const float retention = inputs.airborne ? .9954f : .95f;
    // Each axis adds only the difference from its decayed target. The x87
    // sequence retains yaw Z and pitch X until after the subtraction.
    state.yaw *= retention;
    const dvec3 yaw_target = dvec3(column(body.rotation, 1)) * (yaw * forces.mass * tuning.turning_factor);
    vec3 delta = vec3(yaw_target) - state.yaw;
    delta.z = float(yaw_target.z - state.yaw.z);
    body.angular_momentum += delta;
    limit_ride_angular_momentum(body, forces.mass);
    state.yaw += delta;

    state.pitch *= retention;
    const float scale = float(double(forces.mass) * tuning.turning_factor * pitch);
    const dvec3 pitch_target = -dvec3(column(body.rotation, 0)) * double(scale);
    delta = vec3(pitch_target) - state.pitch;
    delta.x = float(pitch_target.x - state.pitch.x);
    body.angular_momentum += delta;
    // The first angular velocity calculation is overwritten by the second
    // (G 10016170), before the last limit and the final momentum decay.
    velocity.angular = angular_velocity(body);
    limit_ride_angular_momentum(body, forces.mass);
    state.pitch += delta;
    body.angular_momentum *= retention;
}
} // namespace

std::optional<RockReaction> prepare_ride_impulses(RideBody& body, RideVelocity& velocity, RideImpulseState& state,
                                                  const RideImpulseTuning& tuning, const RideForceTuning& forces,
                                                  GroundControls& controls, const RideImpulseInputs& inputs,
                                                  HalfpipeRide* pipe) {
    if (inputs.release_push) {
        // G 100963b4 / 1009dda0: the prior tick caches the third column at +3a8.
        const double push = double(forces.mass) * tuning.start_push_impulse_speed;
        const vec3 impulse(dvec3(column(body.rotation, 2)) * (inputs.reversed ? -push : push));
        apply_ride_impulse(body, velocity, impulse, vec3(0));
    }
    const auto reaction = rock_impact(body, velocity, tuning, forces.mass, controls, inputs);
    if (allows_direction(controls) && velocity.linear.y > 0) {
        compensate_speed(body, velocity.linear, forces.mass,
                         controls.halfpipe ? tuning.halfpipe_reference_speed : tuning.reference_speed,
                         controls.halfpipe ? tuning.halfpipe_reference_speed_factor : tuning.reference_speed_factor);
    }
    // G 10098ac9–10098b56: the wall response is outside the compensation gate.
    if (pipe) pipe->before_turn(body, velocity, controls, inputs);
    turn(body, velocity, state, tuning, forces, controls, inputs);
    return reaction;
}
} // namespace boarder
