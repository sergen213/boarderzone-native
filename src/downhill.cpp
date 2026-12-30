#include "downhill.hpp"
#include "rider_config.hpp"
#include "halfpipe.hpp"
#include "trick_tracker.hpp"

namespace boarder {
DownhillSettings read_downhill_settings(const RiderConfig& config, const BoardConfig& board) {
    return {read_ride_force_tuning(config), board.friction, read_ride_impulse_tuning(config, board.speed_scale),
            read_ride_finish_tuning(config), read_ride_control_tuning(config)};
}

DownhillState start_downhill(const HeightField& terrain, const RideStart& start) {
    const auto p = start.body.position;
    RideFinish motion{};
    motion.speed = start.speed;
    motion.no_contact = start.no_contact;
    motion.clearance = float(ride_surface_height(terrain, p.x, p.z) - p.y);
    motion.previous_clearance = motion.clearance;
    return {start.body, start.velocity, start.inertia, motion, {}, true};
}

DownhillResult step_downhill(DownhillState& state, const DownhillSettings& settings, const RideSurface& surface,
                             const RideInputState& keys, const RideAnimation& animation,
                             const RideIntersections& intersections) {
    auto& body = state.body;
    auto& velocity = state.velocity;
    const auto& terrain = surface.terrain();
    const auto material = surface.sample(body.position.x, body.position.z);
    const float mass = settings.forces.mass;
    const bool airborne = state.motion.no_contact;
    const float speed = state.motion.speed;
    const auto input = ride_controls(settings.controls, keys, speed, animation.entry_state);
    const auto& event = intersections.event;
    GroundControls controls{animation.falling, input.squatting, animation.state, animation.first_offset,
                            animation.second_offset, input.steering, input.cant_angle, event.pipe != nullptr,
                            animation.direction_scale};
    const bool push = animation.entry_state == 10 && release_ride_push(animation.state_seconds, animation.animation_state);
    const auto& heights = animation.heights;
    const glm::vec3 tip{0, heights[animation.reversed ? 2 : 1], animation.reversed ? -.42f : .42f};
    const RideImpulseInputs action{speed, airborne, animation.reversed, push, material.blended.player_fall, tip,
                                   animation.pending_state, keys.cant, animation.pitch};
    auto reaction = prepare_ride_impulses(body, velocity, state.targets, settings.impulse, settings.forces,
                                          controls, action, event.pipe);

    GroundForces drag;
    if (airborne) drag.resistance = ride_air_resistance(settings.forces, velocity.linear, controls.falling);
    else drag = ride_ground_forces(settings.forces, settings.board, material.blended, controls,
                                   body.rotation, velocity.linear, speed);
    std::array<glm::vec3, 3> forces;
    forces[0] = drag.resistance;
    if (drag.direction) forces[1] = *drag.direction;
    const unsigned count = drag.direction ? 3 : 2;
    forces[count - 1] = gravity_force(mass);
    const std::span<const glm::vec3> applied(forces.data(), count);
    RideBody previous = body;
    float seconds = .01f;
    velocity = integrate_body(body, applied, seconds);
    limit_ride_angular_momentum(body, mass);
    std::optional<SweepImpact> impact;
    auto* scene = intersections.scene;
    std::optional<SweepHit> computed;
    if (scene) {
        // G 100985f6..10098634 seeds both hull banks before the first
        // integration after placement. The trial still moves that hull.
        const auto shape = ride_hull(state.first_step_after_placement ? previous : body, scene->board);
        const auto& previous_shape = state.first_step_after_placement ? shape : scene->previous_shape;
        computed = sweep_ride_objects(previous, previous_shape, body, shape, velocity.linear, scene->objects,
                                      &scene->obstacle_cache);
        scene->previous_shape = shape;
    }
    state.first_step_after_placement = false;
    // G 10099521 caps the sweep at one pass. The residual step goes
    // straight to board probes and later hull separation, not another hit.
    const auto* hit = scene ? (computed ? &*computed : nullptr) : first_sweep_hit(velocity.linear, intersections.solids);
    if (hit) {
        impact = sweep_impact(body, velocity.linear, *hit, mass);
        if (auto fall = rate_ride_impact(impact->local_velocity_change, settings.impulse, controls,
                                         animation.reversed, reaction ? 2 : animation.pending_state)) reaction = fall;
        seconds = reintegrate_sweep(body, velocity, previous, *hit, impact->impulse, controls, applied, mass).seconds;
    }
    std::optional<float> selected_scene_radius;
    const auto scenery = scene ? ride_object_contacts(body, heights, scene->objects, &scene->obstacle_cache,
                                                       intersections.select_scene_contact ? &selected_scene_radius : nullptr)
                               : intersections.scenery;
    const auto contact = evaluate_board_contact(terrain, body, heights, velocity.linear, scenery);
    // G 1009a0d2 and 1009aca9: signal a fall even in the air. Landing
    // observes the incoming basis and direction before momentum reduction.
    if (event.tricks && (controls.falling || contact.probes[3].corrected)) event.tricks->fall();
    if (airborne && !contact.no_contact) {
        // G 1009ab6f..1009ab9d disarms prediction, not the wall used for balance.
        if (event.pipe) event.pipe->landing();
        if (event.tricks) event.tricks->landing(forward_projection(body.rotation, travel_direction(velocity.linear)));
    }
    const auto target = event.pipe ? event.pipe->balance_target(animation.balance_target) : animation.balance_target;
    const ContactResponseInputs response_input{state.inertia, mass, material.blended.friction_factor, animation.suppress_drag,
                                               target, heights, airborne, seconds};
    const auto response = apply_contact_response(body, velocity, previous, contact, terrain, response_input, controls);
    // G 1009aff6: rate the first landing loss, not the final corrected
    // velocity. An earlier tumble owns state 2; an upper-body fall wins.
    if (response.landing_velocity_change && !response.started_fall && !reaction)
        reaction = rate_ride_impact(*response.landing_velocity_change, settings.impulse, controls,
                                    animation.reversed, animation.pending_state);
    // G 1009b28d: keep a shift if the mesh still overlaps. A clear query
    // rolls it back and halves it. Only clear queries count toward five.
    if (scene) {
        separate_ride_objects(body, previous.position, scene->previous_shape, scene->objects, terrain,
                              &scene->obstacle_cache);
        // A sweep may have replaced the tick's initial basis at the impact.
        scene->previous_rotation = previous.rotation;
    } else if (!intersections.retry_overlaps.empty()) {
        auto shift = intersections.separation_normal * .2f;
        for (bool overlaps : intersections.retry_overlaps) {
            if (overlaps) {
                body.position += shift;
                previous.position += shift;
            } else shift *= .5f;
        }
    }
    finish_ride(body, velocity, previous.position, state.motion, terrain, contact, settings.finish, animation.jump, event);
    return {contact, response, previous.position, reaction, impact, seconds, push,
            controls.falling || response.started_fall, input, scenery, hit ? hit->collision_sound : RideSoundEvent{},
            selected_scene_radius, computed ? computed->tree_impact : std::nullopt};
}
} // namespace boarder
