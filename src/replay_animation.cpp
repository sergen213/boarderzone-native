#include "replay_animation.hpp"

#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace boarder {
namespace {
// Supreme_Game.dll 10169f28: 50-byte slots addressed by the in-record IDs.
constexpr std::array<std::string_view, 44> handles{
    "canting_down0", "canting_down0_tilt", "canting_down1", "canting_down1_tilt", "canting_squat",
    "push", "b_flip_push", "f_flip_push", "bs_spin_push", "fs_spin_push", "ollie",
    "landing", "landing_left", "landing_right", "on_air", "stance_simple", "start_push",
    "fall_roll", "fall_roll_air", "fall_ground_face", "fall_ground_back", "fall_falling_face",
    "fall_falling_back", "tumble_front", "tumble_back", "tumble_left", "tumble_right", "null_trick",
    "trick0", "trick1", "trick2", "trick3", "trick4", "trick5", "trick6", "trick7",
    "trick8", "trick9", "trick10", "trick11", "trick12", "trick13", "trick14", "trick15"
};

nlohmann::json describe(const ReplayClip& clip) {
    return {{"index", clip.index}, {"handle", clip.handle()}, {"phase", clip.phase}};
}

template<class T>
nlohmann::json describe(const ReplayBlend<T>& blend) {
    return {{"first", describe(blend.first)}, {"second", describe(blend.second)},
            {"second_weight", blend.second_weight}};
}
} // namespace

std::string_view ReplayClip::handle() const {
    return handles.at(index);
}

ReplayAnimation decode_replay_animation(std::span<const char> sample) {
    static_assert(std::endian::native == std::endian::little);
    if (sample.size() != 109) throw std::runtime_error("Expected one 109-byte v5 replay sample");
    const auto word = [&](std::size_t offset) {
        std::uint32_t value;
        std::memcpy(&value, sample.data() + offset, sizeof(value));
        return value;
    };
    const auto scalar = [&](std::size_t offset) {
        const float value = std::bit_cast<float>(word(offset));
        if (!std::isfinite(value)) throw std::runtime_error("Non-finite replay animation value");
        return value;
    };
    const auto fraction = [&](std::size_t offset) {
        const float value = scalar(offset);
        if (value < 0 || value > 1) throw std::runtime_error("Replay animation fraction outside [0, 1]");
        return value;
    };
    const auto clip = [&](std::size_t offset) {
        const auto index = word(offset);
        if (index >= handles.size()) throw std::runtime_error("Unknown replay animation index");
        return ReplayClip{index, fraction(offset + 8)};
    };
    const auto pair = [&](std::size_t offset) {
        return ReplayBlend<ReplayClip>{clip(offset), clip(offset + 4), fraction(offset + 16)};
    };
    // Only the first byte at +100 is a flag; +101..103 need not be zero.
    if (sample[100] != 0 && sample[100] != 1) throw std::runtime_error("Invalid replay animation flip flag");
    return {{pair(0), pair(20), fraction(40)}, scalar(92), scalar(96), sample[100] != 0};
}

nlohmann::json describe_replay_animation(const ReplayAnimation& animation) {
    return {{"pose", describe(animation.pose)}, {"left_leg_adjustment", animation.left_leg_adjustment},
            {"right_leg_adjustment", animation.right_leg_adjustment}, {"flip_output_z", animation.flip_output_z}};
}
} // namespace boarder
