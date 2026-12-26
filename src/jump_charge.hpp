#pragma once

#include <glm/vec3.hpp>
#include <nlohmann/json_fwd.hpp>
#include <string_view>
#include <vector>

namespace boarder {
class Installation;
struct Setting;

struct JumpTuning {
    float initial_fraction, max_load_time, move_time, max_impulse;
};
JumpTuning read_jump_tuning(const Installation& game, std::string_view player_config);
JumpTuning read_jump_tuning(const std::vector<Setting>& general, const std::vector<Setting>& player);

// One attempt, starting on the eligible state-1 branch. The caller resolves
// contact, animation sync and competing transitions, not this timer model.
// Deferred: state mismatch. Released also covers forced release (input +10).
enum class JumpInput { deferred, held, released };
enum class JumpRelease { none, short_tap = 4, charged = 5 };
struct JumpCharge {
    bool charging = false;
    float load_time = 0;
    float load_fraction = 0; // +00, distinct from the pending release at +04
    JumpRelease release = JumpRelease::none;
    float move_time = 0;
    float pending = 0;

    // One simulation update. Returns the +80 pulse, zero outside transfer.
    float step(const JumpTuning& tuning, JumpInput input);
};

// Inputs at the gated physics branch, not estimates from terrain or a replay.
struct JumpContact {
    glm::vec3 direction; // [ebp-150], before V3_Neg
    glm::vec3 projection_axis; // physics +42c
    float scale, minimum, maximum, offset; // physics +4e0..+4ec
};
glm::vec3 jump_impulse(const JumpTuning& tuning, float pulse, const JumpContact& contact);

nlohmann::json inspect_jump_charge(const Installation& game, std::string_view player_config, unsigned held_ticks);
} // namespace boarder
