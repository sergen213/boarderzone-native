#pragma once
#include "downhill.hpp"

namespace boarder {
struct RiderConfig;
struct RideDispatchTuning {
    float on_air_height_limit, stance_change_speed_limit, stance_min_change_time;
    float fall_end_speed, fall_wait_time, trick_break_ang_momentum_scale;
};
RideDispatchTuning read_ride_dispatch_tuning(const RiderConfig& config);

// G 10095df0. State numbers are shared with the animation and physics steps.
// An impact queues a transition; it doesn't replace this tick's animation.
struct RideDispatch {
    int state = 1, pending_state = 12, previous_state = 1, recovery_state = 1;
    int direction = 4, trick = 0; // tumble direction (+84), air gesture (+6c)
    float state_seconds = 0, stance_seconds = 0, fall_seconds = 0, charge_air_seconds = 0;
    float first_offset = 0, second_offset = 0;
    bool reversed = false, falling = false;
    JumpCharge charge;

    void accept(const DownhillResult& result);
    void hit_by_rider(DownhillState& rider, const DownhillSettings& settings, glm::vec3 impulse);
    void reset(); // Retains stance. Automatic reset is already applied by dispatch_ride.
};

struct RideDispatchFrame {
    int entry_state, state, pending_state, animation_state;
    float state_seconds; // Timer BEFORE updating, for the push impulse rule.
    float first_offset, second_offset, pitch;
    bool reversed, falling;
    RideJump jump;
    bool reset_requested, damp_rotation;
};

// G 10095f40: keyboard path, once per tick before animation and physics.
// Pass the preceding animation state and the current balance prediction (+94).
// On reset_requested restore the body before physics; on damp_rotation call
// break_ride_trick before integrating. Feed the result back via accept().
RideDispatchFrame dispatch_ride(RideDispatch& control, const RideDispatchTuning& tuning,
                                const DownhillSettings& settings, const DownhillState& downhill,
                                const RideInputState& keys, int animation_state, bool balance_ready);
void break_ride_trick(RideBody& body, const RideDispatchTuning& tuning);
} // namespace boarder
