#pragma once
#include "movement.hpp"
#include <nlohmann/json_fwd.hpp>
#include <string_view>

namespace boarder {
struct RiderConfig;
class Installation;

struct RideControlTuning {
    float squat_control_factor, squat_speed_limit;
};
struct RideControls {
    bool squatting;
    float steering, cant_angle;
};

RideControlTuning read_ride_control_tuning(const RiderConfig& config);
// State at dispatch (after any queued change), not the resulting state sent
// to the force step. Pass the effective input, including any finish turn.
RideControls ride_controls(const RideControlTuning& tuning, const RideInputState& keys, float speed, int entry_state);

nlohmann::json inspect_ride_controls(const Installation& game, std::string_view player_config, unsigned ticks);
} // namespace boarder
