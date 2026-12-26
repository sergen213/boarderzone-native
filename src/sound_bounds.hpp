#pragma once

#include <algorithm>
#include <glm/vec3.hpp>

namespace boarder {
// Use the rider's last indexed pose, not the interpolated audio emitter.
// The observer takes every resident of each visited octree node. A rider
// spans at most two leaves per axis and cannot contain a whole leaf.
inline bool rider_in_sound_range(glm::vec3 eye, glm::vec3 position) {
    // Both editions split the stock scene while node volume > 8 * 8000,
    // then insert in the overlapping children: nine splits, 16 x 19.71875 x 16.
    const auto share_leaf = [](float listener, float rider, float scene_max) {
        float scene_min = -4096.f;
        const float upper = std::min(listener + 100.f, rider + 2.f);
        const float lower = std::max(listener - 100.f, rider - 2.f);
        if (upper <= scene_min || lower >= scene_max) return false;
        if (lower < upper) return true;

        // Disjoint intervals can still share a leaf. Only a split in the
        // closed gap separates them: touching a cell face is not overlap.
        for (int depth = 0; depth < 9; ++depth) {
            const float split = (scene_min + scene_max) * .5f;
            if (lower < split) scene_max = split;
            else if (upper > split) scene_min = split;
            else return false;
        }
        return true;
    };
    return share_leaf(eye.x, position.x, 4096.f) &&
           share_leaf(eye.y, position.y, 6000.f) &&
           share_leaf(eye.z, position.z, 4096.f);
}
} // namespace boarder
