#pragma once

#include "world_config.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace boarder {
class TextureSequence {
public:
    explicit TextureSequence(const Settings& spec);
    std::vector<std::string> files; // Game-relative names, in playback order. Empty disables animation.

    float start(std::uint32_t& seed) const;
    // One paint's unscaled count, independent of playback direction.
    float advance(float phase, double cycles) const;
    // Absolute replay/video sample from start(), not a live advance with its one-wrap limit.
    float phase_at(float initial, double ticks) const;
    std::size_t index(float phase) const;

private:
    float delta_;
};
} // namespace boarder
