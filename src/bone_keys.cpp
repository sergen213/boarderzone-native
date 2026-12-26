#include "bone_keys.hpp"
#include "bone_math.hpp"
#include "media_reader.hpp"

#include <stdexcept>

namespace boarder {
namespace {
// Supreme_Game 1007d40f passes these tolerances to Sequence::Optimize.
constexpr float min_dot = 0.99996f;
constexpr float max_distance = 0.05f;

struct Frame {
    float time;
    bone::Transform pose;
};

bool redundant(const Frame& left, const Frame& middle, const Frame& right) {
    const float t = float((double(middle.time) - left.time) / (double(right.time) - left.time));
    const auto position = bone::lerp(left.pose.position, right.pose.position, t);
    const double x = double(position.x) - middle.pose.position.x;
    const double y = double(position.y) - middle.pose.position.y;
    const double z = double(position.z) - middle.pose.position.z;
    // BNI 10002b90 rounds the squared norm, not its square root, to float.
    const float distance_squared = float(z * z + y * y + x * x);
    if (distance_squared > double(max_distance) * max_distance) return false;

    // Only interpolation chooses the short arc. The error test uses a signed dot.
    const auto q = bone::reduction_rotation(left.pose.rotation, right.pose.rotation, t);
    const auto& m = middle.pose.rotation;
    const float dot = float(double(q.x) * m.x + double(q.y) * m.y + double(q.z) * m.z + double(q.w) * m.w);
    return dot >= min_dot;
}
} // namespace

std::vector<std::uint32_t> rider_bone_keys(const media::Track& track, std::uint32_t keys_per_bone) {
    if (keys_per_bone < 2) throw std::runtime_error("Rider animation needs at least two frames");
    if (keys_per_bone == 2) return {0, 1};

    const auto frame = [&](std::uint32_t index) {
        const auto key = track.key(index);
        return Frame{key.time, bone::decode(key)};
    };
    std::vector<std::uint32_t> retained;
    retained.reserve(keys_per_bone);
    retained.push_back(0);
    auto left = frame(0);
    auto middle = frame(1);
    for (std::uint32_t i = 2; i < keys_per_bone; ++i) {
        const auto right = frame(i);
        // BNI 10002947 retries from the same left key after removing the middle.
        // Once accepted, a key is never reconsidered against a later endpoint.
        if (!redundant(left, middle, right)) {
            retained.push_back(i - 1);
            left = middle;
        }
        middle = right;
    }
    retained.push_back(keys_per_bone - 1);
    return retained;
}
} // namespace boarder
