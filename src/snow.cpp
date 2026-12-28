#include "snow.hpp"
#include "dust_probe.hpp"
#include "live_ride.hpp"
#include "remote_rider.hpp"
#include "mesh_materials.hpp"
#include "recorded_rig.hpp"
#include "replay_clock.hpp"
#include "review_actor.hpp"
#include "ride_objects.hpp"
#include "ride_surface.hpp"
#include "shadow_projection.hpp"
#include "trail_pose.hpp"
#include "world_config.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace boarder {
namespace {
glm::vec3 add_particle_lights(const render::SceneParams& camera, glm::vec3 position, glm::vec3 lighting) {
    for (const auto& lamp : camera.points) {
        const float fade = glm::max(0.f, 1.f - glm::distance(lamp.position, position) / lamp.range);
        lighting += lamp.color * fade * fade;
    }
    return lighting;
}
} // namespace

glm::vec3 particle_light(const render::SceneParams& camera, glm::vec3 position) {
    return add_particle_lights(camera, position, camera.ambient + 0.25f * camera.sun.color);
}
std::uint32_t particle_color(glm::vec3 lighting, float alpha) {
    const auto rgb = glm::uvec3(glm::clamp(lighting, 0.f, 1.f) * 255.f);
    return (std::uint32_t(glm::clamp(alpha, 0.f, 1.f) * 255.f) << 24) | rgb.r | (rgb.g << 8) | (rgb.b << 16);
}
void prepare_quads(std::vector<render::Vertex>& vertices, std::vector<std::uint32_t>& indices, unsigned count,
                   std::array<unsigned, 6> corners) {
    vertices.resize(count * 4);
    indices.reserve(count * 6);
    for (unsigned i = 0; i < count; ++i) {
        const auto first = i * 4;
        for (unsigned corner = 0; corner < 4; ++corner)
            vertices[first + corner].uv0 = glm::vec2(float(corner & 1), float(corner >> 1));
        for (auto corner : corners) indices.push_back(first + corner);
    }
}

namespace {
void prepare_dust_quads(std::vector<render::Vertex>& vertices, std::vector<std::uint32_t>& indices, unsigned count) {
    // G 10114550/101144b0, 101146c0/10114620: bottom-left first in eye space.
    constexpr std::array<glm::vec2, 4> uv{{{0, 0}, {1, 0}, {1, 1}, {0, 1}}};
    constexpr std::array<unsigned, 6> corners{0, 1, 3, 1, 2, 3};
    vertices.resize(count * 4);
    indices.reserve(count * 6);
    for (unsigned i = 0; i < count; ++i) {
        const auto first = i * 4;
        for (unsigned corner = 0; corner < 4; ++corner) vertices[first + corner].uv0 = uv[corner];
        for (auto corner : corners) indices.push_back(first + corner);
    }
}

// G 10048670 shades visible flakes, new powder and both ribbon endpoints.
auto snow_lighting(const CourseScene& scene) {
    const auto contribution = [&scene](unsigned id, glm::vec3 position) {
        const auto& lamp = scene.lamps[id];
        return flake_illumination(lamp.light.position, position, lamp.light.color,
                                  lamp.intensity, lamp.light.range);
    };
    return SnowLighting(scene.lamp_grid, scene.lighting.ambient, scene.lighting.sun.color, contribution);
}
} // namespace

void Snowfall::load(const CourseSource& source, CourseScene& scene, const CourseQuality& quality, int density,
                    std::optional<bool> lighting) {
    illuminated_ = lighting.value_or(quality.snowflakes_lit);
    const auto* snow = find_setting(source.level, "Global_Snowing_Class");
    if (!snow) {
        scene.warnings.emplace("No Global_Snowing_Class in level");
        return;
    }
    const auto& settings = snow->children;
    // G 100405b2..10040c20: a partial class inherits the initializer's defaults.
    const auto amount = number(settings, "num_of_snowflakes", 1600);
    const auto flakes = snowfall_count(amount, quality.snowflake_amount, density);
    if (!flakes) return;
    // G 100425e0: a signed corner offset, not a box extent. Zero leaves
    // all four corners at the clipped point without disabling snowfall.
    size_ = number(settings, "flake_scale", .15f);
    field_.emplace(source.grid, vector3(settings, "box_size", {50, 40, 50}), number(settings, "speed", .03f), flakes);
    if (quality.enable_texturing) {
        const SnowfallTexture texture(settings);
        // G 1004103a passes texture_use_mipmap to Get_Texture.
        snow_.material.baseTexture = source.textures.texture(texture.name, texture.format,
                                                             {texture.width, texture.height}, texture.mipmaps);
    }
    // G 100411fd: ONE + ONE, no distance fog or depth writes.
    snow_.material.blend = render::BlendMode::Sum;
    snow_.material.fog = render::FogMode::None;
    snow_.material.cull = render::CullMode::None;
    snow_.material.depthWrite = snow_.material.lit = false;
    // G 1004278f uses the diagonal from UV 00 to UV 11.
    prepare_quads(vertices_, indices_, flakes, {0, 1, 3, 3, 2, 0});
    snow_.mesh = source.renderer.createMesh(
        {.vertices = vertices_, .indices = indices_, .dynamic = true, .debugName = "Course snowfall"});
    if (!snow_.mesh) throw std::runtime_error("Cannot upload snowfall geometry");
}

void Snowfall::draw(render::IRenderer& renderer, const CourseScene& scene, SceneryTime time, float wind) {
    if (!field_) return;
    const auto& camera = scene.lighting;
    const auto axes = glm::transpose(glm::mat3(camera.view));
    const bool absolute = time.replay || wind != 0;
    if (absolute) field_->seek(camera.cameraPosition, -axes[2], time.ticks, wind);
    else field_->paint(camera.cameraPosition, -axes[2], time.cycles, time.rate);
    const SnowClipPlanes clip(camera.projection, camera.view);
    const auto sunlight = illuminated_ ? 0u : snowflake_color(clamp_snow_light(camera.sun.color));
    const auto lighting = snow_lighting(scene);
    const SnowflakeQuad shape(axes, size_);
    visible_ = 0;
    for (const auto& flake : field_->particles()) {
        const auto position = flake.position;
        if (absolute && position.y >= flake.ground) continue;
        // G 100429e0 clips the point before lighting it and expanding the quad.
        if (!clip.visible(position)) continue;
        const auto color = illuminated_ ? snowflake_color(lighting.sample(position)) : sunlight;
        auto* quad = vertices_.data() + visible_ * 4;
        const auto corners = shape.corners(position);
        for (unsigned corner = 0; corner < corners.size(); ++corner) {
            quad[corner].position = corners[corner];
            quad[corner].color = color;
        }
        ++visible_;
    }
    if (!visible_) return;
    snow_.indexCount = visible_ * 6;
    renderer.updateMesh(snow_.mesh, std::span(vertices_).first(visible_ * 4),
                        std::span(indices_).first(snow_.indexCount));
    renderer.draw(snow_);
}

namespace {
render::Material snowmark_material(render::TextureHandle texture) {
    render::Material material;
    material.baseTexture = texture;
    material.blend = render::BlendMode::AlphaBlend;
    material.cull = render::CullMode::None;
    material.depthWrite = material.lit = false;
    return material;
}
} // namespace

detail::TrailDrawing::~TrailDrawing() {
    if (draw_.mesh && !renderer_->deviceLost()) renderer_->destroyMesh(draw_.mesh);
}

void detail::TrailDrawing::create(render::IRenderer& renderer, const TrailSettings& settings,
                                  render::Material material, const char* label) {
    renderer_ = &renderer;
    draw_.material = material;
    vertices_.resize(3 * (settings.segments + 1) * (settings.retained + 1));
    indices_.resize(12 * settings.segments * (settings.retained + 1));
    draw_.mesh = renderer.createMesh({.vertices = vertices_, .indices = indices_, .dynamic = true, .debugName = label});
    if (!draw_.mesh) throw std::runtime_error("Cannot upload " + std::string(label));
}

detail::BoardMarks::BoardMarks(const CourseSource& source, glm::vec2 half_extent)
    : BoardMarks(source, half_extent, read_settings(source.game.require("data/snow_effect/board_trail_config.txt"))) {}

detail::BoardMarks::BoardMarks(const CourseSource& source, glm::vec2 half_extent, const Settings& settings)
    : history_(TrailSettings::load(settings)), half_extent_(half_extent) {
    const auto materials = read_settings(source.game.require(board_trail_material_file(settings)));
    drawing_.create(source.renderer, history_.settings(),
                    snowmark_material(source.textures.texture(board_trail_texture(materials))), "Original board tracks");
}

void detail::BoardMarks::reset() {
    history_.reset();
    drawing_.reset();
}

void detail::BoardMarks::reposition() {
    history_.reposition();
    drawing_.invalidate();
}

void detail::BoardMarks::close() {
    if (history_.close_strip()) drawing_.invalidate();
}

void detail::BoardMarks::sample(const HeightField& grid, const SnowCover& cover, glm::vec3 center,
                                const glm::mat3& axes, BoardSlip slip) {
    history_.sample(grid, cover, center, axes, half_extent_, slip);
    drawing_.invalidate();
}

unsigned detail::BoardMarks::draw(render::IRenderer& renderer, const CourseScene& scene) {
    return drawing_.submit(renderer, scene, history_);
}

namespace {
glm::mat3 board_axes(const BoardFrame& board) {
    const auto& m = board.rotation;
    return {{m[0], m[3], m[6]}, {m[1], m[4], m[7]}, {m[2], m[5], m[8]}};
}
} // namespace

void RiderTrails::load(const CourseSource& source, const CourseScene& scene, std::optional<glm::vec2> board_half_extent) {
    scene_ = &scene;
    const auto load_style = [&](std::string_view file, std::span<Strip> strips, const char* label) {
        const auto settings = read_settings(source.game.require(file));
        const auto config = TrailSettings::load(settings);
        const auto imported = read_settings(source.game.require(board_trail_material_file(settings)));
        // G 1004ea20 selects the import list head. Its shader is carried
        // into the strip; the shipped material is transparent with a 4444 texture.
        const auto& selected = trail_material_settings(imported);
        auto material = snowmark_material(source.textures.texture(trail_material_texture(selected),
                                                                   mesh_texture_format(selected)));
        material.mipFilter = source.textures.mesh_filter(selected);
        for (auto& strip : strips) {
            strip.history.emplace(config);
            strip.drawing.create(source.renderer, config, material, label);
        }
    };
    load_style("data/snow_effect/hand_trail_config.txt", std::span(strips_).first(2), "Original hand tracks");
    load_style("data/snow_effect/body_trail_config.txt", std::span(strips_).last(1), "Original body tracks");
    if (board_half_extent) board_.emplace(source, *board_half_extent);
}

void RiderTrails::reset() {
    visible_ = true;
    if (board_) board_->reset();
    for (auto& strip : strips_) {
        strip.history->reset();
        strip.drawing.reset();
    }
}

void RiderTrails::reposition() {
    visible_ = true;
    if (board_) board_->reposition();
    for (auto& strip : strips_) {
        strip.history->reposition();
        strip.drawing.invalidate();
    }
}

void RiderTrails::set_visible(bool visible) {
    if (visible_ && !visible) {
        if (board_) board_->close();
        for (auto& strip : strips_)
            if (strip.history->close_strip()) strip.drawing.invalidate();
    }
    visible_ = visible;
}

bool RiderTrails::sample_due() {
    // The rider ticks, hides and resets all three marks together, so their
    // phases coincide. Do not advance the phase while the rider is hidden.
    return visible_ && strips_[left_hand].history->due();
}

bool RiderTrails::board_due() {
    return visible_ && board_ && board_->due();
}

void RiderTrails::sample(const HeightField& grid, const SnowCover& cover, const TrailPose& pose) {
    const auto sample = [&](Strip& strip, glm::vec3 first, const glm::vec3* second) {
        strip.history->sample_contact(grid, cover, first, second);
        strip.drawing.invalidate();
    };
    sample(strips_[left_hand], pose.left_hand, &pose.left_elbow);
    sample(strips_[right_hand], pose.right_hand, &pose.right_elbow);
    sample(strips_[body], pose.body, nullptr);
}

void RiderTrails::sample_board(const HeightField& grid, const SnowCover& cover, const BoardFrame& board,
                               const TrackPoint& body, glm::vec3 velocity) {
    const auto axes = board_axes(board);
    board_->sample(grid, cover, board.position, axes, board_slip(grid, body, velocity, axes[2]));
}

RiderTrailStats RiderTrails::draw(render::IRenderer& renderer) {
    const auto board = board_ ? board_->draw(renderer, *scene_) : 0;
    const auto submit = [&](Strip& strip) {
        return strip.drawing.submit(renderer, *scene_, *strip.history);
    };
    const auto left = submit(strips_[left_hand]);
    const auto right = submit(strips_[right_hand]);
    return {left + right, submit(strips_[body]), board};
}

void BoardEffects::load(const CourseSource& source, const CourseScene& scene, bool original_tracks, bool powder,
                        float wind, glm::vec2 board_half_extent, PoseSampler* recorded_sampler) {
    board_half_extent_ = board_half_extent;
    recorded_sampler_ = recorded_sampler;
    scene_ = &scene;
    if (original_tracks) marks_.emplace(source, board_half_extent);
    if (!powder) return;
    const auto settings = [&](std::string_view file) {
        return read_settings(source.game.require("data/snow_effect/particles/" + std::string(file)));
    };
    const auto emitter = DustEmitter::load(settings("tst_board_emitter_config.txt"));
    // G 10117aaa constructs Dust_Mover. Its inherited enable flag is not
    // read by the rider's launch, update or drawing paths.
    const auto mover = emitter.enabled ? settings("dust_mover_config.txt") : Settings{};
    const auto stream_settings = settings("snow_stream_config.txt");
    const auto stream = StreamConfig::load(stream_settings);
    if (!emitter.enabled && !stream.enabled) return;
    trail_.emplace(emitter, stream);
    crosswind_ = wind * .15f;
    // G 101186ef and 101146c0: both batches use straight alpha and
    // depth testing, with lighting baked into vertex colors.
    auto& material = powder_.material;
    material.fog = render::FogMode::None;
    material.blend = render::BlendMode::AlphaBlend;
    material.depthWrite = material.lit = false;
    material.cull = render::CullMode::None;
    if (stream.enabled) {
        auto& ribbon = ribbon_.item.material;
        ribbon = material;
        // G 1011886f: the ribbon uses mip levels by default, its shadow does not.
        if (!number(stream_settings, "use_mipmap", 1)) ribbon.mipFilter = render::MipFilter::None;
        if (scene.enable_texturing)
            ribbon.baseTexture = source.textures.texture(text(stream_settings, "texture_file", "testdata/matto.tga"),
                                                         text(stream_settings, "texture_format", "4444"));
        ribbon_.create(source.renderer, stream.max_columns, stream.rows, "Board snow stream");
        load_stream_shadow(source, stream);
    }
    if (!emitter.enabled) return;
    const float limit = number(mover, "max_particles", 100);
    if (!(limit >= 1 && limit <= 16384 && std::floor(limit) == limit))
        throw std::runtime_error("Invalid dust particle capacity");
    pool_.emplace(unsigned(limit), number(mover, "minimum_alpha", .03125f), number(mover, "resistance_constant", .5f));
    prepare_dust_quads(vertices_, indices_, unsigned(limit));
    // G 101140dc/1011403c and 1011444e/101143ae request 8888 without mipmaps.
    powder_.material.mipFilter = render::MipFilter::None;
    if (!number(mover, "null_texture", 0))
        powder_.material.baseTexture = source.textures.texture(
            text(mover, "particle", "data/snow_effect/particles/gfx/particle.tga"), "8888");
    powder_.mesh = source.renderer.createMesh({.vertices = vertices_, .indices = indices_, .dynamic = true,
                                              .debugName = "Board powder"});
    if (!powder_.mesh) throw std::runtime_error("Cannot upload board powder");
}

void BoardEffects::reset() {
    if (marks_) marks_->reset();
    if (pool_) pool_->reset();
    if (trail_) trail_->reset();
    next_sample_ = recoveries_ = 0;
}

BoardEffects::Sample BoardEffects::advance(bool airborne, bool emitting, float dispatch_time) {
    DustTrail::Probe action;
    if (trail_) {
        const float dt = trail_->begin_dispatch(dispatch_time);
        if (dt != 0) {
            if (pool_) pool_->accumulate(dt);
            action = trail_->schedule(dt, airborne, emitting);
        }
    }
    if (!emitting && marks_) marks_->close();
    return {action, emitting && marks_ && marks_->due()};
}

void BoardEffects::present() {
    if (pool_) pool_->present();
    if (trail_) trail_->present();
}

void BoardEffects::refresh(Sample sample, const HeightField& grid, const SnowCover& cover,
                          const BoardFrame& board, const TrackPoint& body, glm::vec3 velocity) {
    const auto axes = board_axes(board);
    const auto slip = board_slip(grid, body, velocity, axes[2]);
    if (sample.mark) marks_->sample(grid, cover, board.position, axes, slip);
    if (!sample.powder) return;
    const auto source = dust_probe(grid, board.position, velocity, axes, board_half_extent_, slip);
    auto birth = trail_->refresh(sample.powder, source, cover);
    if (!birth || !pool_->accepts(birth->alpha)) return;
    const auto color = trail_->tint(snow_lighting(*scene_).sample(birth->position));
    birth->velocity.x += crosswind_;
    pool_->admit(*birth, color);
}

void BoardEffects::reposition() {
    if (marks_) marks_->reposition();
    if (pool_) pool_->reset();
    if (trail_) trail_->reposition();
}

void BoardEffects::step(const LiveRide& ride, const SnowCover& cover, bool emitting) {
    const auto generation = ride.recovery_count();
    if (generation != recoveries_) {
        // G 10088150 reopens the emitters after the pre-move visibility
        // switch. Leave the model/board nodes and rider shadow latched;
        // the reset does not show those nodes or clear retained marks.
        recoveries_ = generation;
        reposition();
        emitting = true;
    }
    const auto action = advance(ride.frame().airborne, emitting);
    if (!action) return;
    const auto p = ride.frame().position;
    refresh(action, ride.terrain(), cover, ride.physics_board(), {p.x, p.y, p.z}, ride.published_velocity());
}

void BoardEffects::step_remote(const HeightField& grid, const SnowCover& cover, const RemoteRider& remote,
                               bool leaving) {
    const auto action = advance(remote.airborne(), remote.effects_before());
    if (action) {
        // G 10082e6f: the mover reads the last board publication, but the
        // current predicted body and +118 sample estimate, not impact velocity.
        const auto& p = remote.body().position;
        refresh(action, grid, cover, remote.board_before(), {p.x, p.y, p.z}, remote.estimated_velocity());
    }
    if (marks_ && leaving) marks_->close();
}

void BoardEffects::step_review(const HeightField& grid, const SnowCover& cover, const PoseSampler& rig,
                               const ReviewFrame& frame, bool emitting, bool reversing, float dispatch_time) {
    const auto action = advance(frame.airborne, emitting, dispatch_time);
    if (action) {
        // G 10080157/79: current contact, geometry and slip, but the board
        // published before this dispatch. Reverse strips discard frozen links.
        if (action.mark && reversing) marks_->reset();
        const auto& p = frame.origin;
        refresh(action, grid, cover, rig.published_board(frame.path, frame.board_before),
                {p.x, p.y, p.z}, frame.velocity);
    }
    if (marks_ && frame.visible_before && !frame.visible) marks_->close();
}

void BoardEffects::seek(const HeightField& grid, const SnowCover& cover, const Trajectory& recording, std::size_t sample) {
    if (!recorded_sampler_ || (!trail_ && !marks_)) return;
    if (next_sample_ > sample + 1) reset();
    const auto count = recording.points.size();
    while (next_sample_ <= sample) {
        const auto tick = next_sample_++;
        // G 10080150/79 reads the new segment before 10080236 places the
        // next board. At an integral viewer tick the body is at that tick,
        // but contact and velocity can still come from the preceding segment.
        const auto pair = replay_pair(count, tick);
        const auto action = advance(recording.no_contact.at(pair.current), true);
        if (action) {
            const auto board = recorded_sampler_->published_board(recording, RecordedRig::before(count, tick));
            refresh(action, grid, cover, board, recording.points[tick], replay_velocity(recording.points, pair.current));
        }
        present();
    }
}

BoardEffectStats BoardEffects::draw(render::IRenderer& renderer) {
    BoardEffectStats result;
    if (marks_) result.trail_segments = marks_->draw(renderer, *scene_);
    if (pool_) result.particles = draw_dust(renderer);
    if (trail_ && trail_->stream()) draw_stream(renderer, *trail_->stream(), result);
    return result;
}

unsigned detail::TrailDrawing::submit(render::IRenderer& renderer, const CourseScene& scene, const BoardTrail& trail) {
    if (dirty_) {
        unsigned used = 0, count = 0;
        const float lift = trail.settings().lift;
        for (unsigned strip = 0; strip < trail.strip_count(); ++strip) {
            bool first = true;
            for (const auto& row : trail.strip(strip)) {
                if (!first) {
                    // G 100504c0: two quads with a shared center ridge.
                    constexpr unsigned faces[]{0,3,4, 0,4,1, 1,4,5, 1,5,2};
                    for (auto offset : faces) indices_[count++] = used - 3 + offset;
                }
                first = false;
                for (unsigned i = 0; i < 3; ++i) {
                    const auto& lane = row.lanes[i];
                    auto& vertex = vertices_[used++];
                    vertex.position = lane.position(lift);
                    vertex.uv0 = {.5f * i, row.v};
                    const auto rgb = ground_light(lane.surface, lane.light_normal, scene,
                                                  scene.lighting.ambient, scene.trail_shadows);
                    vertex.color = particle_color(rgb, lane.alpha);
                }
            }
        }
        draw_.indexCount = count;
        if (count) renderer.updateMesh(draw_.mesh, std::span(vertices_).first(used),
                                       std::span(indices_).first(count));
        dirty_ = false;
    }
    if (draw_.indexCount) renderer.draw(draw_);
    return draw_.indexCount / 12;
}

unsigned BoardEffects::draw_dust(render::IRenderer& renderer) {
    if (pool_->particles().empty()) return 0;
    const auto axes = glm::transpose(glm::mat3(scene_->lighting.view));
    auto* quad = vertices_.data();
    for (const auto& particle : pool_->particles()) {
        const auto& motion = particle.motion;
        const auto right = axes[0] * motion.size;
        const auto up = axes[1] * motion.size;
        const auto bottom_left = motion.position - .5f * (right + up);
        quad[0].position = bottom_left;
        quad[1].position = bottom_left + right;
        quad[2].position = bottom_left + right + up;
        quad[3].position = bottom_left + up;
        for (unsigned corner = 0; corner < 4; ++corner) quad[corner].color = particle.rgba;
        quad += 4;
    }
    const unsigned count = pool_->particles().size();
    powder_.indexCount = count * 6;
    renderer.updateMesh(powder_.mesh, std::span(vertices_).first(count * 4), std::span(indices_).first(powder_.indexCount));
    renderer.draw(powder_);
    return count;
}

void BoardEffects::StripMesh::create(render::IRenderer& renderer, unsigned columns, unsigned cells, const char* label) {
    rows = cells;
    vertices.resize(columns * (rows + 1));
    indices.resize((columns - 1) * rows * 6);
    item.mesh = renderer.createMesh({.vertices = vertices, .indices = indices, .dynamic = true, .debugName = label});
    if (!item.mesh) throw std::runtime_error(std::string("Cannot upload ") + label);
}

void BoardEffects::StripMesh::append(bool first, unsigned row, glm::vec3 position, glm::vec2 uv, std::uint32_t color) {
    auto& vertex = vertices[used];
    vertex.position = position;
    vertex.uv0 = uv;
    vertex.color = color;
    // G 10119880 and 10072e10 use the same diagonal. Never bridge strips.
    if (!first && row != rows) {
        const auto previous = used - (rows + 1);
        indices[count++] = previous;
        indices[count++] = used;
        indices[count++] = previous + 1;
        indices[count++] = used;
        indices[count++] = used + 1;
        indices[count++] = previous + 1;
    }
    ++used;
}

unsigned BoardEffects::StripMesh::submit(render::IRenderer& renderer) {
    if (!count) return 0;
    item.indexCount = count;
    renderer.updateMesh(item.mesh, std::span(vertices).first(used), std::span(indices).first(count));
    renderer.draw(item);
    used = count = 0;
    return item.indexCount / 3;
}

void BoardEffects::load_stream_shadow(const CourseSource& source, const StreamConfig& config) {
    const unsigned rows = stream_shadow_rows(config.rows);
    if (!rows) return;
    const auto mesh = read_settings(source.game.require("data/snow_effect/particles/shadows/stream_shadow_mesh_config.txt"));
    const float limit = number(mesh, "max_items", 400);
    if (limit < 0 || limit != std::floor(limit)) throw std::runtime_error("Invalid stream shadow vertex budget");
    // +54 counts vertices, not quads. The stream's own 65,536-vertex
    // limit bounds the allocation even if the mesh specifies a larger cap.
    const unsigned columns = unsigned(std::min(limit, float(config.max_columns * (rows + 1)))) / (rows + 1);
    if (columns < 2) return;
    const auto settings = read_settings(source.game.require("data/snow_effect/particles/shadows/stream_shadow_config_1.txt"));
    shadow_blend_ = number(settings, "blend_coef", .5f);
    shadow_lift_ = number(settings, "height_from_ground", .15f);
    sun_intensity_ = source.light.sun_intensity;
    auto& material = stream_shadow_.item.material;
    material = powder_.material;
    material.blend = render::BlendMode::InverseModulate;
    if (!number(mesh, "use_mipmap", 0)) material.mipFilter = render::MipFilter::None;
    const auto texture = text(mesh, "texture_file", "");
    if (scene_->enable_texturing && !texture.empty())
        material.baseTexture = source.textures.texture(texture, text(mesh, "texture_format", "4444"));
    stream_shadow_.create(source.renderer, columns, rows, "Projected board snow stream");
}

void BoardEffects::draw_stream(render::IRenderer& renderer, const SnowStream& stream, BoardEffectStats& stats) {
    const auto& config = stream.config();
    const auto lighting = snow_lighting(*scene_);
    const auto tint = [&](glm::vec3 position) {
        return config.light_weight * lighting.sample(position) + (1 - config.light_weight) * config.color;
    };
    // G 1011a030: ping-pong each axis independently, not a sprite atlas.
    const auto mirror = [](unsigned phase, unsigned length) {
        const float fraction = float(phase % length) / length;
        return phase % (length * 2) < length ? fraction : 1.f - fraction;
    };
    bool project = stream_shadow_.rows != 0;
    const auto begin_strip = [&](unsigned columns) {
        // G 10072e10 stops at the first whole grid that will not fit.
        // The independent, full-resolution ribbon must continue.
        if (project && stream_shadow_.used + columns * (stream_shadow_.rows + 1) > stream_shadow_.vertices.size())
            project = false;
        return true;
    };
    stream.visit_strips(begin_strip, [&](bool first, unsigned phase, const StreamOpacity& opacity,
                                        std::span<const StreamPoint> points) {
        const float u = mirror(phase, config.texture_columns);
        auto color = tint(points.front().position);
        const auto color_step = (tint(points.back().position) - color) / float(config.rows);
        float alpha = opacity.bottom;
        // G 10119641: advance RGB before writing, alpha afterwards.
        // A one-interval custom stream has just its two endpoints.
        const float alpha_step = (opacity.top - alpha) / std::max(1u, config.rows - 1);
        for (unsigned row = 0; row <= config.rows; ++row) {
            color += color_step;
            ribbon_.append(first, row, points[row].position, {u, mirror(row, config.texture_rows)},
                           particle_color(color, alpha));
            alpha += alpha_step;
        }
        if (!project) return;
        const auto top = points.back().position;
        StreamShadowLight light(top);
        for (const auto id : scene_->lamp_grid.at(top.x, top.z)) {
            const auto& lamp = scene_->lamps[id];
            light.consider(lamp.light.position, lamp.intensity);
        }
        const auto toward_light = light.direction(-scene_->lighting.sun.direction, sun_intensity_);
        const auto& grid = *scene_->shadow_grid;
        const auto projected = stream_shadow_receiver(grid, top, toward_light);
        emit_stream_shadow(points, opacity, projected, shadow_blend_, shadow_lift_,
            [&](double x, double z) { return ride_surface_height(grid, float(x), float(z)); },
            [&](unsigned row, glm::vec3 position, float shade) {
                stream_shadow_.append(first, row, position, {u, mirror(row, config.texture_rows)},
                                      particle_color(glm::vec3(shade), 1));
            });
    });
    stats.stream_triangles = ribbon_.submit(renderer);
    stats.stream_shadow_triangles = stream_shadow_.submit(renderer);
}
} // namespace boarder
