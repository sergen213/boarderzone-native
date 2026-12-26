#pragma once
#include <glm/vec3.hpp>
#include <optional>

namespace boarder {
struct RiderImpulses {
    glm::vec3 first, second;
};

// G 100026c6–100029f6, after overlap. Use the cached centers and velocities
// (+3b4, +37c) in pair traversal order. Both world impulses act at zero arm.
std::optional<RiderImpulses> rider_impulses(glm::vec3 first_position, glm::vec3 second_position,
                                           glm::vec3 first_velocity, glm::vec3 second_velocity,
                                           float first_mass, float second_mass);
} // namespace boarder
