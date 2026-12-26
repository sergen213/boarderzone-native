#pragma once
#include "ride_forces.hpp"

namespace boarder {
struct RiderConfig;
struct HalfpipeRide;

struct RideImpulseTuning {
    // Both reference speeds include board compensation; neither factor does.
    float reference_speed, reference_speed_factor;
    float halfpipe_reference_speed, halfpipe_reference_speed_factor;
    float board_dir_scale_air, updown_dir_scale, turning_factor;
    float start_push_speed_limit, start_push_impulse_speed;
    float rock_fall_speed_limit, rock_fall_speed_factor, fall_impulse_limit, tumble_impulse_limit;
};
RideImpulseTuning read_ride_impulse_tuning(const RiderConfig& config, float board_speed_scale);
glm::vec3 rival_brake_impulse(glm::vec3 velocity, float mass, float brake);

// G 10096330, only on the synchronized state-1 path after jump/trick checks.
bool can_start_push(const RideImpulseTuning& tuning, float speed, bool airborne, bool input_button_5,
                    bool override_active);
// G 10096382, only in state 10. Compare the timer before the tick increment.
bool release_ride_push(float state_seconds, int animation_state);

struct RideImpulseState {
    glm::vec3 yaw{}, pitch{}; // previous targets, physics +438 and +444
};
struct RideImpulseInputs {
    float speed; // cached +394, before any push
    bool airborne, reversed, release_push; // +370, controls +39, state 10 -> 1 on this tick
    double player_fall; // material blend before rounding to float
    glm::vec3 rock_offset; // local +Z tip, or -Z tip for reversed stance
    int pending_state; // controls +14, 12 when none
    bool cant; // controls +97, disabled during overridden steering
    float pitch; // signed controls +2c, already adjusted for stance
};
struct RockReaction {
    int recovery_state, direction; // controls +20/+84, queue state 2 at +14
};
// G 10096f60: body-local velocity change, not the world-space impulse.
// Both a fall and a tumble queue state 2; only a fall immediately sets +98.
std::optional<RockReaction> rate_ride_impact(glm::vec3 local_velocity_change, const RideImpulseTuning& tuning,
                                             GroundControls& controls, bool reversed, int pending_state);

// Apply once before resistance and integration. Compensation changes momentum
// but not velocity.linear. The course flag selects speed tuning independently
// of whether a wall correction is active.
std::optional<RockReaction> prepare_ride_impulses(RideBody& body, RideVelocity& velocity, RideImpulseState& state,
                                                  const RideImpulseTuning& tuning, const RideForceTuning& forces,
                                                  GroundControls& controls, const RideImpulseInputs& inputs,
                                                  HalfpipeRide* pipe = nullptr);
} // namespace boarder
