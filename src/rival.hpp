#pragma once
#include "start_body.hpp"
#include <optional>
#include <span>

namespace boarder {
struct RivalFrame {
    glm::vec3 position, velocity, right;
    float speed;
    int state;
    bool falling, reversed;
    glm::vec3 forward{};
    bool terminal = false;
};
struct RivalCommand {
    RideInputState keys{};
    std::optional<RideSpawn> teleport;
    float brake = 0;
    bool simplify = false;
    bool blink_hidden = false;
    bool pose_hidden = false; // observer culling or blink, independent of solid contacts
};
struct EvasionTuning {
    float range_sq, short_sq, too_short_sq, curve_modifier, factor;
};
// Other riders in iteration order, excluding the rider. Clamp after the last correction.
float evade_rivals(const RivalFrame& rider, std::span<const RivalFrame> others, float steering,
                   const EvasionTuning& tuning, bool& simplify);
} // namespace boarder
