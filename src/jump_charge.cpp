#include "jump_charge.hpp"

#include "installation.hpp"
#include "rider_config.hpp"
#include <algorithm>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace boarder {
namespace {
constexpr float tick = 0.01f;
constexpr std::string_view general_config = "Data/Characters/plrgencnf.txt";

float fraction(const JumpTuning& tuning, float time) {
    // G 100966b4 and 10096b70: the US motion traces record x87 control
    // word 0x027f. Round the division, multiply and add to 53 bits each.
    const double ratio = time >= tuning.max_load_time ? 1.0 : double(time) / tuning.max_load_time;
    return float(tuning.initial_fraction + (1.0 - tuning.initial_fraction) * ratio);
}
} // namespace

JumpTuning read_jump_tuning(const Installation& game, std::string_view player_config) {
    return read_jump_tuning(read_settings(game.require(general_config)), read_settings(game.require(player_config)));
}

JumpTuning read_jump_tuning(const Settings& general, const Settings& player) {
    const JumpTuning tuning{initial_jump_fraction(general), rider_number(general, "jump_max_load_time", 2),
                            rider_number(general, "jump_move_time_len", .04f),
                            rider_number(player, "max_jump_impulse", 450)};
    // G 10096b70: zero saturates the load ratio before the division.
    if (tuning.max_load_time < 0) throw std::runtime_error("jump_max_load_time cannot be negative");
    if (tuning.move_time < 0) throw std::runtime_error("jump_move_time_len cannot be negative");
    if (tuning.max_impulse <= 0) throw std::runtime_error("max_jump_impulse must be positive");
    return tuning;
}

float JumpCharge::step(const JumpTuning& tuning, JumpInput input) {
    if (release == JumpRelease::none && input != JumpInput::deferred) {
        if (!charging) {
            // 1009626a, 10096304: the press enters state 3 at time zero.
            charging = input == JumpInput::held;
        } else {
            // 10096575 precedes the input test at 1009666c, even on release.
            load_time += tick;
            load_fraction = load_time > tick ? fraction(tuning, load_time) : 0;
            if (input == JumpInput::released) {
                charging = false;
                const bool tap = load_time < 0.08f;
                release = tap ? JumpRelease::short_tap : JumpRelease::charged;
                pending = tap ? 0.7f : load_fraction;
            }
        }
    }
    if (pending <= 0) return 0;

    // 10096bb9..10096c03 runs on the release update too. FST (not FSTP)
    // preserves the unrounded sum on the x87 stack for the strict comparison.
    const double elapsed = double(move_time) + tick;
    move_time = float(elapsed);
    if (elapsed <= tuning.move_time) return 0;
    const float pulse = pending;
    pending = 0;
    return pulse;
}

glm::vec3 jump_impulse(const JumpTuning& tuning, float pulse, const JumpContact& contact) {
    if (pulse <= 0) return glm::vec3(0);
    // 1009b5ac..1009b705: x + (z + y), clamp contact first, then store
    // the scaled pulse as a float before applying the rider's limits.
    const auto& d = contact.direction;
    const auto& a = contact.projection_axis;
    const double dot = double(d.x) * a.x + (double(d.z) * a.z + double(d.y) * a.y);
    const double factor = std::clamp<double>(contact.offset - dot * contact.scale, contact.minimum, contact.maximum);
    const float scaled = float(pulse * factor);
    const double magnitude = double(tuning.max_impulse) * std::clamp(scaled, tuning.initial_fraction, 1.f);
    return {float(-d.x * magnitude), float(-d.y * magnitude), float(-d.z * magnitude)};
}

nlohmann::json inspect_jump_charge(const Installation& game, std::string_view player_config, unsigned held_ticks) {
    using nlohmann::json;
    const auto tuning = read_jump_tuning(game, player_config);
    JumpCharge charge;
    for (unsigned i = 0; i < held_ticks; ++i) {
        const auto previous = charge.load_time;
        charge.step(tuning, JumpInput::held);
        if (i && charge.load_time == previous) break; // Float timer no longer advances.
    }
    const float held_time = charge.load_time;
    float pulse = charge.step(tuning, JumpInput::released);
    unsigned delay = 0;
    while (charge.pending > 0) {
        const float previous = charge.move_time;
        pulse = charge.step(tuning, JumpInput::deferred);
        ++delay;
        if (!pulse && charge.move_time == previous)
            throw std::runtime_error("jump_move_time_len exceeds the advancing range of the jump timer");
    }
    return {{"player_config", player_config}, {"general_config", general_config},
            {"assumptions", "Eligible press, immediate state match, no interruption; contact and impulse application not simulated"},
            {"jump_init_magnitude_factor", tuning.initial_fraction}, {"jump_max_load_time", tuning.max_load_time},
            {"jump_move_time_len", tuning.move_time}, {"max_jump_impulse", tuning.max_impulse},
            {"held_ticks", held_ticks}, {"load_time_before_release", held_time}, {"load_time", charge.load_time},
            {"load_fraction", charge.load_fraction}, {"release_state", held_ticks ? json(int(charge.release)) : json(nullptr)},
            {"ticks_after_release_to_transfer", pulse ? json(delay) : json(nullptr)},
            {"move_time", charge.move_time}, {"transfer_fraction", pulse},
            {"impulse_magnitude_if_contact_factor_is_one", pulse ? tuning.max_impulse * std::max(tuning.initial_fraction, pulse) : 0.f}};
}
} // namespace boarder
