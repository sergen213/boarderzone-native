#pragma once
#include "contact_response.hpp"
#include "ride_controls.hpp"
#include "ride_finish.hpp"
#include "ride_impulse.hpp"
#include "ride_sweep.hpp"
#include "ride_objects.hpp"
#include "start_body.hpp"

namespace boarder {
struct DownhillSettings {
    RideForceTuning forces;
    BoardFriction board;
    RideImpulseTuning impulse;
    RideFinishTuning finish;
    RideControlTuning controls;
};
DownhillSettings read_downhill_settings(const RiderConfig& config, const BoardConfig& board);

// Physics owns these across ticks. Animation sync, control transitions and
// intersection tests are separate producers, never sources for a new pose.
struct DownhillState {
    RideBody body;
    RideVelocity velocity;
    RideBasis inertia;
    RideFinish motion;
    RideImpulseState targets;
    bool first_step_after_placement = false;
};
DownhillState start_downhill(const HeightField& terrain, const RideStart& start);
struct RideAnimation {
    int entry_state, state, pending_state, animation_state;
    float state_seconds, first_offset, second_offset, pitch, direction_scale;
    bool reversed, falling, suppress_drag;
    BoardProbeHeights heights;
    glm::vec3 balance_target;
    RideJump jump;
};
struct RideSceneQuery {
    std::span<const RideObject> objects;
    BoardFrame board;
    RideHull previous_shape;
    RideBasis previous_rotation{}; // G +3f0, before the last integration
    RideObstacleCache obstacle_cache{};
};
struct RideIntersections {
    std::span<const SweepHit> solids;
    std::array<SceneryContact, 4> scenery;
    glm::vec3 separation_normal;
    std::span<const bool> retry_overlaps;
    RideSceneQuery* scene = nullptr; // live mesh queries instead of captured inputs
    RideEvent event{};
    bool select_scene_contact = false;
};
struct DownhillResult {
    BoardContact contact;
    ContactResponse response;
    glm::vec3 previous_position;
    std::optional<RockReaction> reaction;
    std::optional<SweepImpact> impact;
    float integrated_seconds;
    bool released_push, falling;
    RideControls input;
    std::array<SceneryContact, 4> scenery;
    RideSoundEvent collision_sound{};
    std::optional<float> selected_scene_radius;
    std::optional<TreeImpact> tree_impact{};
};
DownhillResult step_downhill(DownhillState& state, const DownhillSettings& settings, const RideSurface& surface,
                             const RideInputState& keys, const RideAnimation& animation,
                             const RideIntersections& intersections);
} // namespace boarder
