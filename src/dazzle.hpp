#pragma once

#include "world.hpp"

#include <cstdint>
#include <span>

namespace boarder {
// Only a change to the observer cube re-registers lamps. Rotation,
// animation and changes in occlusion do not release a slot.
class DazzleSelection {
public:
    void load(std::size_t limit, std::size_t carriers);
    std::span<const std::size_t> select(const SceneryBounds& cube, std::span<const LampCarrier> carriers,
                                       std::span<const CourseLamp> lamps);

private:
    struct Candidate {
        std::uint64_t order;
        std::size_t first, count;
    };
    SceneryBounds previous_{};
    std::size_t limit_ = 0;
    std::vector<Candidate> candidates_;
    std::vector<std::size_t> active_;
};

struct DazzleSizes {
    float glow, centre;
};
DazzleSizes dazzle_sizes(const LampHalo& halo, glm::vec4 eye);

// The visibility marker is a separate pass. Its biased depth and its
// one-pixel offset must not alter the size or position of either sprite.
std::optional<glm::vec3> dazzle_sample(glm::vec4 clip, float bias, const render::Rect& viewport,
                                       const glm::mat4& inverse_projection);
} // namespace boarder
