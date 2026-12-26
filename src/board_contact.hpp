#pragma once
#include "movement.hpp"
#include "ride_surface.hpp"
#include <limits>

namespace boarder {
// Body-local Y at the board centre, positive Z and negative Z respectively.
using BoardProbeHeights = std::array<float, 3>;
inline constexpr std::array board_probe_offsets{0.f, .42f, -.42f}; // G 101c2548

// Sample the animation's world-space board transform before integrating the body.
// Omit the previous heights on the initial tick and after a reset.
BoardProbeHeights board_probe_heights(const RideBody& body, glm::vec3 board_position,
                                      const RideBasis& board_rotation, const BoardProbeHeights* previous = nullptr);

// G 1009bef0 broad phase, not a collision test. Only for already eligible objects.
bool overlaps_board_query(glm::vec3 position, glm::vec3 object_center, float object_radius);

// Per-probe output of the separate scenery narrow phase (G 1009cc30).
struct SceneryContact {
    float depth = std::numeric_limits<float>::max();
    glm::vec3 normal{};
};

enum class ContactSource { none, terrain, scenery };
struct ProbeContact {
    glm::vec3 position, corrected_position, normal;
    float terrain_clearance, depth;
    ContactSource source;
    bool corrected;
};
struct BoardContact {
    // Centre, positive Z, negative Z and upper body. A hit need not move the probe.
    std::array<ProbeContact, 4> probes;
    float maximum_clearance = 0;
    bool no_contact = true, scenery_contact = false;
};

// G 10099d53: after integration, before reconstructing the body from corrected
// points. With no scenery results this tests terrain only.
BoardContact evaluate_board_contact(const HeightField& terrain, const RideBody& body,
                                    const BoardProbeHeights& heights, glm::vec3 velocity,
                                    const std::array<SceneryContact, 4>& scenery = {});

nlohmann::json inspect_board_contact(const Installation& game, std::string_view course_config,
                                     std::string_view dat, std::size_t sample);
} // namespace boarder
