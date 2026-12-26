#include "rider_shadow.hpp"
#include "live_ride.hpp"
#include "replay_clock.hpp"
#include "ride_forces.hpp"
#include "ride_objects.hpp"
#include "snow.hpp"
#include "world_config.hpp"

#include <cmath>
#include <limits>
#include <stdexcept>

namespace boarder {
namespace {
struct Marker {
    std::string name, attachment;
    float radius;
};

// G 100a5a7d, 100a5dc5 compare complete segment names. In particular,
// Point_ is disabled, and the board never comes from a Plane segment.
std::vector<Marker> read_markers(const Settings& settings) {
    std::vector<Marker> result;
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
        for (unsigned i = 0; i < markers.size(); ++i) {
            const auto& point = markers[i];
            level.markers.push_back(rig.info_point(point.name));
            if (point.attachment.empty()) continue;
            const auto to = std::ranges::find(markers, point.attachment, &Marker::name);
            if (to != markers.end())
                level.links.push_back({i, unsigned(to - markers.begin()), point.radius, to->radius});
        }
        // Bound the whole mesh, not each file separately. Only one detail
        // level is active; the temporary projection holds one light at a time.
        const unsigned quads = unsigned(level.links.size()) + 1;
        capacity = std::max(capacity, quads * level.max_lights);
        if (capacity > 4096) throw std::runtime_error("Excessive rider shadow mesh: " + path);
        corners_.resize(std::max(corners_.size(), std::size_t(4 * quads)));
        points_.resize(std::max(points_.size(), markers.size()));
    }
    if (levels_.empty()) return;
    const auto observer = read_settings(game.require("data/general/observer_config.txt"));
    constexpr std::array distances{5.f, 10.f, 25.f, 50.f, 100.f};
    for (unsigned i = 0; i < distances.size(); ++i) {
        const auto distance = number(observer, "lod_distance" + std::to_string(i + 1), distances[i]);
        distance_squared_[i] = distance * distance;
    }
    grid_ = &source.grid;
    renderer_ = &source.renderer;
    half_extent_ = half_extent;
    sun_color_ = vector3(block(source.level, "Light_Class"), "sun_shadow_color", glm::vec3(1));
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
    // At the live endpoint both the node and the origin subtracted from
    // physical board corners use the same displayed pose (G 1008f270).
    const auto origin = frame.display_position();
    project(scene, eye, ride.sampler(), ride.foot_animation(), origin, frame.rotation,
            ride.physics_board(), origin, first_person);
}

void RiderShadow::prepare(const CourseScene& scene, glm::vec3 eye, PoseSampler& rig, const Trajectory& path,
                          double sample, const glm::mat4& world, bool first_person) {
    if (!enabled()) return;
    // The board helper subtracts the destination position at fraction 1,
    // even while the node is being drawn between recorded positions.
    const auto index = std::size_t(std::ceil(replay_display_tick(sample)));
    const auto& p = path.points[index];
    project(scene, eye, rig, rig.recorded_animation(index), world[3], glm::mat3(world),
            rig.recorded_board(path, index), {p.x, p.y, p.z}, first_person);
}

void RiderShadow::project(const CourseScene& scene, glm::vec3 eye, const PoseSampler& rig, const ReplayAnimation& pose,
                          glm::vec3 origin, const glm::mat3& basis, const BoardFrame& board, glm::vec3 board_origin,
                          bool first_person) {
    // G 10014ea0: exactly on a boundary still selects the nearer level.
    const auto delta = origin - eye;
    const float distance = glm::dot(delta, delta);
    auto lod = distance_squared_.size();
    while (lod && distance <= distance_squared_[lod - 1]) --lod;
    const auto& level = levels_[std::min(lod, levels_.size() - 1)];
    auto lamps = scene.lamp_grid.at(origin.x, origin.z);
    lamps = lamps.first(std::min(lamps.size(), std::size_t(level.max_lights - 1)));
    hide();
    const bool project_sun = first_person || !scene.lighting.shadows;
    if (!project_sun && lamps.empty()) return;
    auto points = std::span(points_).first(level.markers.size());
    rig.shadow_points(level.markers, points, pose);
    for (auto& point : points) point = basis * point;
    const auto& m = board.rotation;
    const auto x = glm::vec3(m[0], m[3], m[6]) * half_extent_.x;
    const auto z = glm::vec3(m[2], m[5], m[8]) * half_extent_.y;
    const auto center = board.position - board_origin;
    const std::array deck{center - x + z, center + x + z, center - x - z, center + x - z};
    std::size_t used = 0;
    const auto append = [&](const ShadowLight& source) {
        const auto count = project_shadow(*grid_, source, origin, points, level.links, deck, corners_);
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
        append({origin + 1000.f * sun, sun, sun_color_, std::numeric_limits<float>::max(), 0});
    }
    // G 100a7fae caps the cell before the sphere test, with no backfill.
    for (const auto id : lamps) {
        const auto& lamp = scene.lamps[id];
        const auto& light = lamp.light;
        const auto offset = light.position - origin;
        const auto squared = glm::dot(offset, offset);
        const auto limit = light.range * light.range;
        if (squared == 0 || squared > limit) continue;
        const glm::vec3 direction(glm::dvec3(offset) * ride_inverse_root(squared));
        append({light.position, direction, light.color, lamp.intensity, limit});
    }
    if (!used) return;
    draw_.indexCount = std::uint32_t(used / 4 * 6);
    draw_.material.baseTexture = level.mask;
    renderer_->updateMesh(draw_.mesh, std::span(vertices_).first(used), std::span(indices_).first(draw_.indexCount));
}

void RiderShadow::draw() const {
    if (draw_.indexCount) renderer_->draw(draw_);
}
} // namespace boarder
