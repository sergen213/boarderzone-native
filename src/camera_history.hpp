#pragma once
#include <cstddef>
#include <glm/vec3.hpp>
#include <vector>

namespace boarder {
struct CameraVelocityHistory {
    // Occupied samples in physical slot order, which also determines sum order.
    std::vector<glm::vec3> samples;
    std::size_t next = 0; // Next overwrite, or append position before the ring fills.
    bool operator==(const CameraVelocityHistory&) const = default;
};
} // namespace boarder
