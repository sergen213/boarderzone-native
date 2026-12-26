#include "remote_pose.hpp"

#include <algorithm>
#include <cstdint>

namespace boarder {
namespace {
// G 10122148..10122334 clamps all four phases and all three weights. The
// receiver multiplies by a stored binary32 reciprocal, not a division by 255.
float fraction(float value) {
    const int count = int(std::clamp(value, 0.f, 1.f) * 255.0);
    return count * (1.f / 255.f);
}

ReplayClip clip(const ReplayClip& source) {
    return {std::uint8_t(source.index), fraction(source.phase)};
}

ReplayBlend<ReplayClip> pair(const ReplayBlend<ReplayClip>& source) {
    return {clip(source.first), clip(source.second), fraction(source.second_weight)};
}

// G 101220d7..10122152: bias before _ftol, with no float store between
// operations. Only the low byte survives; unlike the phases it isn't clamped.
float leg(float adjustment) {
    const auto count = std::uint8_t(int(adjustment * 100.0 + 128.0));
    return (count - 128) * .01f;
}
} // namespace

ReplayAnimation remote_pose_sample(const ReplayAnimation& pose) {
    // G 100850e9 copies the same display buffer as replay recording. The
    // decoder (10122542..1012267d) restores the flip from bit 6, not bit 7
    // (no contact), and puts the interleaved clip IDs back in pair order.
    return {{pair(pose.pose.first), pair(pose.pose.second), fraction(pose.pose.second_weight)},
            leg(pose.left_leg_adjustment), leg(pose.right_leg_adjustment), pose.flip_output_z};
}
} // namespace boarder
