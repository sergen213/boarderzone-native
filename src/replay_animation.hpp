#pragma once

#include <cstdint>
#include <nlohmann/json_fwd.hpp>
#include <span>
#include <string_view>

namespace boarder {
struct ReplayClip {
    std::uint32_t index;
    float phase;

    // Look up this handle in the selected rig's sequence_data, not by file order.
    std::string_view handle() const;
    float seconds(float sequence_duration) const { return phase * sequence_duration; }
};

// Blend evaluated frames, not phases. At 0 or 1 only the selected child is sampled.
template<class T>
struct ReplayBlend {
    T first;
    T second;
    float second_weight;
};

struct ReplayAnimation {
    ReplayBlend<ReplayBlend<ReplayClip>> pose;
    float left_leg_adjustment;
    float right_leg_adjustment;
    bool flip_output_z;
};

// One declared v5 record, before temporal interpolation or model-space corrections.
ReplayAnimation decode_replay_animation(std::span<const char> sample);
nlohmann::json describe_replay_animation(const ReplayAnimation& animation);
} // namespace boarder
