#pragma once
#include "board_contact.hpp"
#include "ride_forces.hpp"
#include <optional>

namespace boarder {
struct ContactResponseInputs {
    RideBasis inertia; // physics +240, not the inverse tensor in RideBody
    float mass; // physics +238
    double friction_factor; // unrounded material blend returned by G 1009be00
    bool suppress_tip_drag; // physics +204
    // Controls +88 after any halfpipe and per-player adjustments (G 1009b0e4).
    // Used only in balanced flight. This is not the normal under the board.
    glm::vec3 airborne_target;
    BoardProbeHeights heights; // same local heights as evaluate_board_contact
    bool was_airborne; // physics +370 before this contact query
    float seconds = .01f; // physics +2d4, duration of the last integration
};
struct ContactResponse {
    bool board_corrected, both_corrected; // physics +373, +372 (board and upper body)
    bool started_fall; // G 100970b0 requests state 11 on upper-body correction
    // G 1009aff6 rates even a zero change, but only on first contact.
    std::optional<glm::vec3> landing_velocity_change{};
};

// Sweep and landing shocks are rated in the rider's incoming frame.
glm::vec3 local_impact_velocity(const RideBasis& rotation, glm::vec3 impulse, float mass);
// G 100994eb: apply immediately after integration, before the swept object test.
void limit_ride_angular_momentum(RideBody& body, float mass);

// G 10099f7f–1009b265. Use the state before the last integration (+328/+334)
// for previous and the resulting body, velocity and controls. Swept object
// hits may have split the step and triggered a fall. Excludes landing notifications,
// subsequent scenery separation and jump impulses.
ContactResponse apply_contact_response(RideBody& body, RideVelocity& velocity, const RideBody& previous,
                                       const BoardContact& contact, const HeightField& terrain,
                                       const ContactResponseInputs& inputs, const GroundControls& controls);

// HTL 10007430. Playback rejects collapsed rows; live physics uses no cutoff.
void orthonormalize_ride_rows(glm::vec3& first, glm::vec3& second, glm::vec3& third,
                              float minimum_squared = 0);

// G 1009b8ad: once per tick, after the later scenery and jump branches.
void finalize_ride_rotation(RideBasis& rotation);
} // namespace boarder
