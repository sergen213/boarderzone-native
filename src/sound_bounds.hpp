#pragma once

#include "sound_cells.hpp"

#include <algorithm>

namespace boarder {
// The observer takes every resident of each visited leaf, even when
// its source box and the eye box are disjoint within that leaf.
inline bool sound_in_range(glm::vec3 eye, glm::vec3 position, float radius) {
    using namespace sound_cell_detail;
    for (unsigned axis = 0; axis < 3; ++axis) {
        const auto listener = leaf_span(eye[axis] - observer_radius, eye[axis] + observer_radius, axis);
        const auto source = leaf_span(position[axis] - radius, position[axis] + radius, axis);
        if (std::max(listener.first, source.first) >= std::min(listener.past, source.past)) return false;
    }
    return true;
}

inline bool rider_in_sound_range(glm::vec3 eye, glm::vec3 position) {
    // Use the last indexed pose, not the interpolated audio emitter.
    return sound_in_range(eye, position, sound_cell_detail::rider_radius);
}

inline bool placement_in_sound_range(glm::vec3 eye, glm::vec3 position) {
    // G US 10109941 / EU 101098a1: fixed sound box, not the model's bounds.
    return sound_in_range(eye, position, sound_cell_detail::placement_radius);
}
} // namespace boarder
