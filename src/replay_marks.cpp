#include "replay_marks.hpp"
#include "live_ride.hpp"
#include "remote_rider.hpp"
#include "review_actor.hpp"
#include "snow.hpp"
#include "trail_pose.hpp"
#include "world_config.hpp"
#include "surface.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace boarder {
namespace {
// Match the rendered grid diagonal exactly. Sampling the smooth spline alone
// would hide narrow marks underneath the coarser mesh at the top of a hill.
float drawn_height(const HeightField& grid, float x, float z) {
    const float step = grid.spacing / (grid.spacing > 2 ? 2 : 1);
    const float left = std::floor(x / step) * step, top = std::floor(z / step) * step;
    const float u = (x - left) / step, v = (z - top) / step;
    const float right = surface_height(grid, left + step, top);
    const float bottom = surface_height(grid, left, top + step);
    if (u + v <= 1) return float(surface_height(grid, left, top)) * (1 - u - v) + right * u + bottom * v;
    return float(surface_height(grid, left + step, top + step)) * (u + v - 1) + right * (1 - v) + bottom * (1 - u);
}

struct TrailGeometry {
    render::Material material;
    // Keep the comparison line narrower than the board it follows.
    float width = .08f, lift = 0, opacity = 1, repeats = 1, distance = 0;
    bool connected = false;
    std::vector<render::Vertex> vertices;
    std::vector<std::uint32_t> indices;

    TrailGeometry(const CourseSource& source, bool ground, unsigned palette, std::size_t capacity) {
        vertices.reserve(capacity * 2);
        indices.reserve(capacity * 6);
        material.blend = render::BlendMode::AlphaBlend;
        material.cull = render::CullMode::None;
        material.depthWrite = false;
        material.lit = ground;
        if (!ground) {
            material.color = ghost_colors.at(palette);
            return;
        }
        const auto config = read_settings(source.game.require("data/snow_effect/board_trail_config.txt"));
        const auto materials = read_settings(source.game.require(text(config, "snow_trail_material_file")));
        material.baseTexture = source.textures.texture(text(block(materials, "material"), "texture"));
        width = number(config, "snow_trail_width");
        lift = number(config, "snow_trail_yoff");
        opacity = number(config, "snow_trail_alpha");
        const auto length = number(config, "snow_trail_lenght");
        repeats = number(config, "snow_trail_tile") / length;
        if (!(width > 0 && width <= 10 && lift > 0 && lift < 1 && opacity >= 0 && opacity <= 1 &&
              length > 0 && repeats > 0 && repeats < 100)) throw std::runtime_error("Invalid board trail configuration");
    }

    void clear() {
        vertices.clear();
        indices.clear();
        connected = false;
        distance = 0;
    }

    void append(const HeightField& grid, const SnowCover& cover, const TrackPoint& point, const TrackPoint& previous,
                const glm::mat3& rotation, bool airborne, float impact) {
        const bool ground = lift > 0;
        const auto snow = ground && !airborne ? cover.trail_at(point.x, point.z) : SnowCover::Trail{};
        if (ground && (!snow.softness || !snow.width_scale || !near_snow(grid, point, rotation[2]))) {
            connected = false;
            return;
        }
        const glm::vec3 center(point.x, point.y, point.z);
        const auto motion = center - glm::vec3(previous.x, previous.y, previous.z);
        const auto step = glm::length(motion);
        if (step < 1e-5f && connected) return;
        const float slip = step > 0 ? std::min(1.f, std::abs(glm::dot(motion, rotation[0])) / step) : 0.f;
        const float edge = std::min(std::abs(rotation[0].y), 1.f);
        // G 1004ff24..1004ffcc scales the lateral offset by board width / 4
        // and the weighted material width (10050e40). Enhanced tracks use the
        // same tile as softness, not G's filtered weights, and widen on skids.
        const float half_width = ground ? width * snow.width_scale * (.25f + .25f * std::max(slip, impact)) : width * .5f;
        const float visibility = ground ? opacity * snow.softness * std::clamp(.30f + .35f * slip + .25f * edge +
                                                              .35f * step + .5f * impact, 0.f, 1.f) : 1;
        const auto first = static_cast<std::uint32_t>(vertices.size());
        if (connected && step <= 2.f) {
            indices.insert(indices.end(), {first - 2, first - 1, first, first, first - 1, first + 1});
            distance += step;
        }
        for (int side = 0; side < 2; ++side) {
            auto& vertex = vertices.emplace_back();
            vertex.position = center + rotation[0] * (side ? half_width : -half_width);
            vertex.normal = -rotation[1];
            if (ground) vertex.position.y = drawn_height(grid, vertex.position.x, vertex.position.z) - lift;
            vertex.uv0 = {float(side), distance * repeats};
            vertex.color = 0xffffffu | (std::uint32_t(std::lround(visibility * 255)) << 24);
        }
        connected = true;
    }
};
} // namespace

void ReplayMarks::load(const CourseSource& source, const Trajectory& recording, bool ground, unsigned palette) {
    const auto count = recording.points.size();
    if (count != recording.orientations.size())
        throw std::runtime_error("Comparison requires an original v5 replay");
    ground_ = ground;
    TrailGeometry geometry(source, ground, palette, count);
    strip_.material = geometry.material;
    index_ends_.reserve(count);
    for (std::size_t sample = 0; sample < count; ++sample) {
        const bool airborne = ground && recording.no_contact.at(sample);
        const bool landed = ground && !airborne && sample && recording.no_contact[sample - 1];
        const float impact = landed ? landing_impact(source.grid, recording, sample) : 0;
        geometry.append(source.grid, source.cover, recording.points[sample], recording.points[sample ? sample - 1 : 0],
                        recording.orientations[sample], airborne, impact);
        index_ends_.push_back(geometry.indices.size());
    }
    if (geometry.indices.empty()) return;
    strip_.mesh = source.renderer.createMesh({.vertices = geometry.vertices, .indices = geometry.indices,
                                              .debugName = ground ? "Recorded board marks" : "Comparison trace"});
    if (!strip_.mesh) throw std::runtime_error("Cannot upload recorded trail");
}

unsigned ReplayMarks::draw(render::IRenderer& renderer, double sample) const {
    if (!strip_.mesh) return 0;
    const auto current = static_cast<std::size_t>(sample);
    const auto end = std::min(current, index_ends_.size() - 1);
    auto strip = strip_;
    // Comparison ribbons show only the preceding three seconds. Ground marks
    // persist up to the seek point, independent of rendering frame rate.
    if (!ground_ && current > 300) strip.firstIndex = index_ends_[std::min(current - 300, end)];
    strip.indexCount = index_ends_[end] - strip.firstIndex;
    if (strip.indexCount) renderer.draw(strip);
    return strip.indexCount / 6;
}

struct LiveSnow::Data {
    // At most one new section per 100 Hz tick. Recycle the oldest mesh
    // after 32,768 moving samples; standing still doesn't evict old tracks.
    static constexpr unsigned segments_per_chunk = 256, max_chunks = 128;
    const HeightField& grid;
    render::IRenderer& renderer;
    SnowCover cover;
    std::optional<TrailGeometry> trail;
    std::optional<BoardEffects> effects;
    struct RiderMarks {
        RiderTrails trails;
        TrailPoseSampler poses;
        unsigned recovery_generation = 0;

        RiderMarks(const CourseSource& source, const CourseScene& scene, const PoseSampler& rig) : poses(rig) {
            trails.load(source, scene);
        }
    };
    std::optional<RiderMarks> rider_marks;
    std::vector<ScenePart> chunks;
    unsigned active = 0, next = 0;
    bool dirty = false, emitting = true;
    unsigned remote_resets = 0;
    std::array<TrackPoint, landing_lookback> history{};
    std::size_t samples = 0, air_ticks = 0;

    Data(const CourseSource& source, const CourseScene& scene, BoardTracks tracks, bool spray, float wind,
         glm::vec2 half_extent, const PoseSampler* rider_trail_rig)
        : grid(source.grid), renderer(source.renderer), cover(source.cover) {
        if (tracks == BoardTracks::persistent) trail.emplace(source, true, 0, segments_per_chunk + 1);
        if (spray || tracks == BoardTracks::original)
            effects.emplace().load(source, scene, tracks == BoardTracks::original, spray, wind, half_extent);
        if (rider_trail_rig) rider_marks.emplace(source, scene, *rider_trail_rig);
    }

    void upload() {
        if (!dirty || trail->indices.empty()) return;
        if (next == chunks.size()) chunks.emplace_back();
        auto& part = chunks[next];
        const auto& vertices = trail->vertices;
        auto& draw = part.draw;
        if (!draw.mesh) {
            draw.material = trail->material;
            draw.mesh = renderer.createMesh({.vertices = vertices, .indices = trail->indices, .dynamic = true,
                                             .debugName = "Live board track"});
            if (!draw.mesh) throw std::runtime_error("Cannot upload live board track");
        } else renderer.updateMesh(draw.mesh, vertices, trail->indices);
        draw.indexCount = trail->indices.size();
        auto low = vertices.front().position, high = low;
        for (const auto& vertex : vertices) {
            low = glm::min(low, vertex.position);
            high = glm::max(high, vertex.position);
        }
        part.center = (low + high) * .5f;
        part.radius = glm::length(high - low) * .5f;
        active = std::max(active, next + 1);
        dirty = false;
    }

    void step_persistent(glm::vec3 position, const glm::mat3& basis, bool airborne) {
        if (!trail) return;
        const TrackPoint point{position.x, position.y, position.z};
        const auto& previous = samples ? history[(samples - 1) % landing_lookback] : point;
        auto& oldest = history[samples % landing_lookback];
        const bool landed = !airborne && air_ticks >= landing_lookback;
        const float impact = landed ? landing_impact(grid, point, previous, basis, &oldest) : 0;
        const auto before = trail->vertices.size();
        trail->append(grid, cover, point, previous, basis, airborne, impact);
        if (trail->vertices.size() != before) {
            dirty = true;
            if (trail->vertices.size() == 2 * (segments_per_chunk + 1)) advance_chunk();
        }
        oldest = point;
        air_ticks = airborne ? air_ticks + 1 : 0;
        ++samples;
    }

    void advance_chunk() {
        // Isolated contacts separated by jumps need not form any triangles.
        if (!trail->indices.empty()) {
            upload();
            next = (next + 1) % max_chunks;
        }
        dirty = false;
        // Preserve the last pair, including its UV phase and actual edge
        // positions, so there is no visible gap at the chunk boundary.
        auto& vertices = trail->vertices;
        vertices[0] = vertices[vertices.size() - 2];
        vertices[1] = vertices.back();
        vertices.resize(2);
        trail->indices.clear();
    }
};

LiveSnow::LiveSnow(const CourseSource& source, const CourseScene& scene, BoardTracks tracks, bool powder, float wind,
                   glm::vec2 board_half_extent, const PoseSampler* rider_trail_rig)
    : data_(std::make_unique<Data>(source, scene, tracks, powder, wind, board_half_extent, rider_trail_rig)) {}
LiveSnow::~LiveSnow() = default;

void LiveSnow::reset() {
    auto& data = *data_;
    data.active = data.next = 0;
    data.samples = data.air_ticks = 0;
    data.dirty = false;
    data.emitting = true;
    data.remote_resets = 0;
    if (data.trail) data.trail->clear();
    if (data.effects) data.effects->reset();
    if (auto& marks = data.rider_marks) {
        marks->trails.reset();
        marks->poses.reset(false);
        marks->recovery_generation = 0;
    }
}

void LiveSnow::reposition() {
    auto& data = *data_;
    data.emitting = true;
    if (data.effects) data.effects->reposition();
    if (auto& marks = data.rider_marks) {
        marks->trails.reposition();
        marks->poses.reset(true);
    }
    if (data.trail) data.trail->connected = false;
    data.samples = data.air_ticks = 0;
}

void LiveSnow::step(const LiveRide& ride, bool emitting) {
    auto& data = *data_;
    if (auto& marks = data.rider_marks) {
        const auto generation = ride.recovery_count();
        if (marks->recovery_generation != generation) {
            marks->recovery_generation = generation;
            marks->trails.reposition();
        }
        if (marks->trails.sample_due())
            marks->trails.sample(data.grid, data.cover, marks->poses.live(ride));
    }
    if (data.effects) data.effects->step(ride, data.cover, emitting);
    // Persistent enhanced marks record the whole route, even off camera.
    const auto& frame = ride.frame();
    data.step_persistent(frame.display_position(), frame.rotation, frame.airborne);
}

void LiveSnow::step_review(const PoseSampler& rig, const ReviewFrame& frame, bool reversing, float dispatch_time) {
    auto& data = *data_;
    if (data.effects)
        data.effects->step_review(data.grid, data.cover, rig, frame, data.emitting, reversing, dispatch_time);
    if (auto& marks = data.rider_marks) {
        if (marks->trails.sample_due()) {
            if (reversing) marks->trails.reset();
            marks->trails.sample(data.grid, data.cover, marks->poses.review(frame));
        }
        if (frame.visible_before != frame.visible) marks->trails.set_visible(frame.visible);
    }
    // A reset reopens emitters but leaves the cone latch unchanged. Only
    // an actual subsequent cone transition can close them again.
    if (frame.visible_before != frame.visible) data.emitting = frame.visible;
    data.step_persistent(frame.origin, frame.basis, frame.airborne);
}

void LiveSnow::step_remote(const RemoteRider& remote, bool visible_before) {
    auto& data = *data_;
    if (data.remote_resets != remote.resets()) {
        data.remote_resets = remote.resets();
        reposition();
    }
    if (!remote.ready()) return;
    const bool visible = remote.visible_for_presentation();
    if (data.effects)
        data.effects->step_remote(data.grid, data.cover, remote, visible_before && !visible);
    if (auto& marks = data.rider_marks) {
        if (marks->trails.sample_due()) {
            const auto pose = marks->poses.placed(remote.helpers_before(), remote.body().position,
                                                 remote.geometry_basis());
            marks->trails.sample(data.grid, data.cover, pose);
        }
        if (visible_before != visible) marks->trails.set_visible(visible);
    }
    if (data.trail) data.step_persistent(remote.body().position, remote.geometry_basis(), remote.airborne());
}

void LiveSnow::present() {
    if (data_->effects) data_->effects->present();
}

std::span<const ScenePart> LiveSnow::prepare_tracks() {
    data_->upload();
    return std::span(data_->chunks).first(data_->active);
}

BoardEffectStats LiveSnow::draw_effects() {
    return data_->effects ? data_->effects->draw(data_->renderer) : BoardEffectStats{};
}

RiderTrailStats LiveSnow::draw_rider_trails() {
    return data_->rider_marks ? data_->rider_marks->trails.draw(data_->renderer) : RiderTrailStats{};
}
} // namespace boarder
