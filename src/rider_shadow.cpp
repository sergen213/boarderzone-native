#include "rider_shadow.hpp"
#include "follow_camera.hpp"
#include "live_ride.hpp"
#include "recorded_rig.hpp"
#include "remote_rider.hpp"
#include "replay_clock.hpp"
#include "review_actor.hpp"
#include "ride_forces.hpp"
#include "ride_objects.hpp"
#include "snow.hpp"
#include "world_config.hpp"

#include <cmath>
#include <limits>
#include <stdexcept>

namespace boarder {
namespace {
// G 100a5a7d, 100a5dc5 compare complete segment names. In particular,
// Point_ is disabled, and the board never comes from a Plane segment.
std::vector<ShadowMarker> read_markers(const Settings& settings) {
    std::vector<ShadowMarker> result;
    for (const auto& entry : settings) {
        if (entry.name != "Point") continue;
        const auto& point = entry.children;
        const float radius = number(point, "radius", 0);
        if (radius < 0 || result.size() >= 256) throw std::runtime_error("Invalid rider shadow points");
        result.push_back({text(point, "name"), text(point, "attach_name", ""), radius});
    }
    return result;
}
} // namespace

void RiderShadow::load(const CourseSource& source, const CourseScene& scene, const PoseSampler& rig,
                       glm::vec2 half_extent) {
    const auto& game = source.game;
    const auto& base = rig.shadow_file();
    if (base.empty()) return;
    unsigned capacity = 0;
    for (unsigned lod = 0; lod < 5; ++lod) {
        const auto path = resource_key(base + "_lod" + std::to_string(lod) + ".txt");
        const auto file = game.files().find(path);
        if (file == game.files().end()) break;
        const auto settings = read_settings(file->second);
        const auto segment = std::ranges::find(settings, std::string_view("Bonemesh"), &Setting::name);
        const Settings defaults;
        const auto& mesh = segment == settings.end() ? defaults : segment->children;
        auto& level = levels_.emplace_back();
        const float limit = number(mesh, "max_shadows", 10);
        if (limit < 1 || limit > 64 || std::trunc(limit) != limit)
            throw std::runtime_error("Invalid rider max_shadows: " + path);
        level.max_lights = unsigned(limit);
        if (scene.enable_texturing)
            level.mask = source.textures.texture(text(mesh, "texture_name", "testdata/shadows/colorshadow.tga"));
        const auto markers = read_markers(settings);
        level.markers.reserve(markers.size());
        for (const auto& point : markers) level.markers.push_back(rig.info_point(point.name));
        level.links = resolve_shadow_links(markers);
        // Bound the whole mesh, not each file separately. Only one detail
        // level is active; the temporary projection holds one light at a time.
        const unsigned quads = unsigned(level.links.size()) + 1;
        capacity = std::max(capacity, quads * level.max_lights);
        if (capacity > 4096) throw std::runtime_error("Excessive rider shadow mesh: " + path);
        corners_.resize(std::max(corners_.size(), std::size_t(4 * quads)));
        points_.resize(std::max(points_.size(), markers.size()));
    }
    if (levels_.empty()) return;
    const auto observer = read_observer_settings(game);
    constexpr std::array distances{5.f, 10.f, 25.f, 50.f, 100.f};
    for (unsigned i = 0; i < distances.size(); ++i) {
        const auto distance = number(observer, "lod_distance" + std::to_string(i + 1), distances[i]);
        distance_squared_[i] = distance * distance;
    }
    grid_ = &source.grid;
    renderer_ = &source.renderer;
    half_extent_ = half_extent;
    sun_color_ = source.light.sun_shadow_color;
    auto& material = draw_.material;
    material.blend = render::BlendMode::InverseModulate;
    material.fog = render::FogMode::None;
    material.cull = render::CullMode::None;
    material.depthWrite = material.lit = false;
    prepare_quads(vertices_, indices_, capacity, {0, 1, 2, 2, 3, 0});
    for (unsigned i = 0; i < capacity * 4; i += 4) std::swap(vertices_[i + 2].uv0, vertices_[i + 3].uv0);
    draw_.mesh = renderer_->createMesh({.vertices = vertices_, .indices = indices_, .dynamic = true,
                                        .debugName = "Projected rider shadow"});
    if (!draw_.mesh) throw std::runtime_error("Cannot upload rider shadow");
}

void RiderShadow::prepare(const CourseScene& scene, glm::vec3 eye, const LiveRide& ride, bool first_person) {
    if (!enabled()) return;
    const auto& frame = ride.frame();
    // Geometry t=0 pairs the prior captured position with the current
    // physics basis (G 10084e90 and 10084dd7), not the previous basis.
    project(scene, eye, ride.sampler(), ride.foot_animation(),
            {ride.draw_origin(), frame.rotation, frame.display_position()}, ride.physics_board(), first_person);
}

void RiderShadow::prepare(const CourseScene& scene, glm::vec3 eye, PoseSampler& rig, const Trajectory& path,
                          double sample, bool first_person) {
    if (!enabled()) return;
    const auto count = path.points.size();
    const auto placement = ShadowPlacement::recorded(path, replay_pair(count, sample));
    // G 1008e138 restores the raw marker frame before shadow projection.
    // G 10080236/4c/65 publishes the board from those held markers and the
    // following record's placement. FPS hides the model, slowing the marker
    // refresh, but leaves the effect eligible (G 1001272f, 1008eb70).
    const auto published = RecordedRig::after(count, std::size_t(sample), first_person ? 10 : 4);
    project(scene, eye, rig, rig.helper_animation(published.helpers), placement,
            rig.published_board(path, published), first_person);
}

void RiderShadow::prepare_review(const CourseScene& scene, glm::vec3 eye, const PoseSampler& rig,
                                 const ReviewFrame& frame, bool first_person) {
    if (!enabled()) return;
    if (!frame.visible) {
        hide();
        return;
    }
    // The shadow uses corrected Geometry and the raw published rig, not
    // the visible destination basis or the previous board used by snow.
    project(scene, eye, rig, rig.helper_animation(frame.rig.helpers), {frame.origin, frame.basis},
            rig.published_board(frame.path, frame.rig), first_person);
}

void RiderShadow::observe_rival_visibility(bool visible, unsigned recovery_generation) {
    // The visibility dispatch precedes movement. Warp and fall recovery both
    // call G 10088150, reopening +40 for shadow Paint without showing the model.
    rival_projection_ = visible ? RivalProjection::normal
        : recovery_generation != rival_recovery_generation_ ? RivalProjection::shadow_only
        : RivalProjection::hidden;
    rival_recovery_generation_ = recovery_generation;
}

void RiderShadow::prepare_rival(const CourseScene& scene, glm::vec3 eye, const PoseSampler& rig,
                                const ReplayAnimation& pose, const LiveFrame& frame, glm::vec3 paint_origin,
                                const BoardFrame& board) {
    if (!enabled()) return;
    if (rival_projection_ == RivalProjection::hidden) {
        hide();
        return;
    }
    // G 10087f65/100a7621 allow the selected shadow to paint. A hidden
    // mesh cannot cast into the enhanced sun map, so retain projected sun.
    project(scene, eye, rig, pose, {paint_origin, frame.rotation, frame.display_position()}, board,
            rival_projection_ == RivalProjection::shadow_only);
}

void RiderShadow::prepare_remote(const CourseScene& scene, glm::vec3 eye, const PoseSampler& rig,
                                 const RemoteRider& remote) {
    // G 10082f53 skips Paint without clearing the mounted geometry or its flags.
    if (!enabled() || !remote.has_sample()) return;
    // G 10087f65 gates projection on +40, not the model cone. Recovery can
    // reopen projection without showing a model to cast the moving sun shadow.
    remote_visible_ = remote.effects_enabled();
    if (!remote_visible_) return;
    project(scene, eye, rig, remote.presented_helpers(), {remote.body().position, remote.geometry_basis()},
            remote.presented_board(), !remote.visible_for_presentation());
}

void RiderShadow::project(const CourseScene& scene, glm::vec3 eye, const PoseSampler& rig, const ReplayAnimation& pose,
                          const ShadowPlacement& placement, const BoardFrame& board, bool force_projected_sun) {
    // G 100a75bb and 100a77dc use the Paint position for LOD and sun
    // source. The lamp cell (100a7e88) and range test use the later origin.
    const auto lod = shadow_distance_band(eye, placement.origin, distance_squared_);
    const auto& level = levels_[std::min(lod, levels_.size() - 1)];
    const auto& origin = placement.cast_origin;
    auto lamps = scene.lamp_grid.at(origin.x, origin.z);
    lamps = lamps.first(std::min(lamps.size(), std::size_t(level.max_lights - 1)));
    hide();
    const bool project_sun = force_projected_sun || !scene.lighting.shadows;
    if (!project_sun && lamps.empty()) return;
    auto points = std::span(points_).first(level.markers.size());
    rig.info_points(level.markers, points, pose);
    const auto deck = placement.place(points, board, half_extent_);
    std::size_t used = 0;
    const auto append = [&](const ShadowLight& source) {
        const auto count = project_shadow(*grid_, source, placement, points, level.links, deck, corners_);
        for (const auto& corner : std::span(corners_).first(count)) {
            auto& vertex = vertices_[used++];
            vertex.position = corner.position;
            vertex.color = corner.color;
        }
    };
    // The optional moving-caster map replaces only the sun. Static ray
    // queries never include riders, and neither enhancement models lamps.
    if (project_sun) {
        const auto sun = -scene.lighting.sun.direction;
        append({placement.origin + 1000.f * sun, sun, sun_color_, std::numeric_limits<float>::max(), 0});
    }
    // G 100a7fae caps the cell before the sphere test, with no backfill.
    for (const auto id : lamps) {
        const auto& lamp = scene.lamps[id];
        const auto& light = lamp.light;
        const auto delta = glm::dvec3(light.position) - glm::dvec3(origin);
        const auto offset = glm::vec3(delta);
        const double xx = double(offset.x) * offset.x, yy = delta.y * delta.y, zz = double(offset.z) * offset.z;
        const double squared = (zz + xx) + yy;
        const double limit = double(light.range) * light.range;
        if (squared == 0 || squared > limit) continue;
        // G 100a8059 compares before the X/Z squares are reloaded from float.
        const auto root_input = float((double(float(zz)) + float(xx)) + yy);
        const glm::vec3 direction(glm::dvec3(offset) * ride_inverse_root(root_input));
        append({light.position, direction, light.color, lamp.intensity, float(limit)});
    }
    if (!used) return;
    draw_.indexCount = std::uint32_t(used / 4 * 6);
    draw_.material.baseTexture = level.mask;
    renderer_->updateMesh(draw_.mesh, std::span(vertices_).first(used), std::span(indices_).first(draw_.indexCount));
}

void RiderShadow::draw() const {
    if (remote_visible_ && draw_.indexCount) renderer_->draw(draw_);
}
} // namespace boarder
