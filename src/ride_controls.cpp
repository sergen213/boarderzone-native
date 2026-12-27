#include "ride_controls.hpp"
#include "ride_forces.hpp"
#include "rider_config.hpp"
#include <cmath>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace boarder {
RideControlTuning read_ride_control_tuning(const RiderConfig& config) {
    // G 10090923..10090987 registers general configuration +7c/+80.
    return {rider_number(config.general, "squat_control_factor", .4f),
            rider_number(config.general, "squat_speed_limit", 12)};
}

RideControls ride_controls(const RideControlTuning& tuning, const RideInputState& keys, float speed, int entry_state) {
    // G 10096223 clears +38 every tick. Only case 1 can set it, before
    // animation sync and jump handling (1009626a..100962a6).
    // Input +04 is named push by the trace reader. Keyboard polls set +05
    // (crouch) identically, but it is +04 that this branch actually tests.
    const bool squat = entry_state == 1 && keys.push && speed > tuning.squat_speed_limit;
    // G 10096751, 10096ac9..10096af7. Cant uses the stored +24 float,
    // not the raw axis or the Cant button (already handled by poll).
    float steering = keys.steering;
    if (squat) steering *= tuning.squat_control_factor;
    return {squat, steering, steering * 0.5f};
}

nlohmann::json inspect_ride_controls(const Installation& game, std::string_view player_config, unsigned ticks) {
    if (!ticks || ticks > 1000000) throw std::runtime_error("Ride control ticks must be in [1, 1000000]");
    const RiderConfig config(game, player_config);
    const auto tuning = read_ride_control_tuning(config);
    const auto forces = read_ride_force_tuning(config);
    constexpr float speed = 20;
    const auto sample = [&](bool cant, bool forward) {
        const RideActions actions{false, true, forward, false, cant, false, false};
        RideInputState keys;
        for (unsigned i = 0; i < ticks; ++i) {
            const float previous = keys.steering;
            keys.poll(actions);
            if (keys.steering == previous) break; // Fixed point under constant input.
        }
        const auto controls = ride_controls(tuning, keys, speed, 1);
        const GroundControls ground{false, controls.squatting, 1, 0, 0, controls.steering, controls.cant_angle, false, 1};
        const auto result = ride_ground_forces(forces, {1, 1}, {1, 1, 1, 0}, ground,
                                               {1, 0, 0, 0, 1, 0, 0, 0, 1}, {0, 0, speed}, speed);
        if (!std::isfinite(result.resistance.z) || !std::isfinite(result.direction->x) || !std::isfinite(result.direction->z))
            throw std::runtime_error("Ride force exceeds float range");
        return nlohmann::json{{"keyboard_steering", keys.steering}, {"squatting", controls.squatting},
                              {"steering", controls.steering}, {"cant_angle_radians", controls.cant_angle},
                              {"resistance_z", result.resistance.z}, {"direction_x", result.direction->x},
                              {"direction_z", result.direction->z}};
    };
    return {{"player_config", player_config}, {"ticks", ticks}, {"speed", speed},
            {"conditions", "Held keys from neutral, one poll per tick. State 1, +Z motion, identity board basis, "
                           "unit board, surface and rider scales. Final forces only; no trajectory integration."},
            {"squat_control_factor", tuning.squat_control_factor}, {"squat_speed_limit", tuning.squat_speed_limit},
            {"right", sample(false, false)}, {"right_cant", sample(true, false)},
            {"right_cant_forward", sample(true, true)}};
}
} // namespace boarder
