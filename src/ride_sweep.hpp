#pragma once
#include "ride_forces.hpp"
#include "ride_sound_event.hpp"
#include <cstddef>
#include <optional>

namespace boarder {
// A presentation observation from the accepted triangle on an authored tree.
// Crown bounds are fitted visual geometry, not the collision broad phase.
struct TreeImpact {
    std::size_t placement;
    glm::vec3 position, crown_low, crown_high;
    float approach_speed; // normal component of the incoming velocity, metres per second
};

// The collision mesh query returns a local lever and an unnormalized world normal.
struct SweepHit {
    float fraction;
    glm::vec3 normal, local_offset;
    RideSoundEvent collision_sound{};
    std::optional<TreeImpact> tree_impact{};
};
struct SweepImpact {
    glm::vec3 impulse, local_velocity_change;
};
struct SweepResult {
    glm::vec3 lever;
    float seconds;
};

// G 100997e4: choose the earliest approaching solid, retaining order on ties.
const SweepHit* first_sweep_hit(glm::vec3 velocity, std::span<const SweepHit> solids);
// G 100998b7: use the completed trial step to compute the impulse and fall test.
SweepImpact sweep_impact(const RideBody& trial, glm::vec3 velocity, const SweepHit& hit, float mass);
// G 10099b82: start from the pre-trial state, with controls after the fall test.
// previous becomes the transform immediately before the final reintegration.
SweepResult reintegrate_sweep(RideBody& body, RideVelocity& velocity, RideBody& previous,
                              const SweepHit& hit, glm::vec3 impulse, const GroundControls& controls,
                              std::span<const glm::vec3> forces, float mass);
} // namespace boarder
