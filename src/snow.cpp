#include "snow.hpp"
#include "body_pose.hpp"
#include "dust_probe.hpp"
#include "ground_draw.hpp"
#include "live_ride.hpp"
#include "remote_rider.hpp"
#include "mesh_materials.hpp"
#include "powder_field.hpp"
#include "recorded_rig.hpp"
#include "replay_clock.hpp"
#include "review_actor.hpp"
#include "ride_objects.hpp"
#include "ride_surface.hpp"
#include "shadow_projection.hpp"
#include "trail_pose.hpp"
#include "trajectory.hpp"
#include "world_config.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <numbers>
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
// G 10114550/101144b0, 101146c0/10114620: bottom-left first in eye space.
constexpr std::array<std::uint32_t, 6> dust_corners{0, 1, 3, 1, 2, 3};

void size_dust_vertices(std::vector<render::Vertex>& vertices, std::size_t count) {
    constexpr std::array<glm::vec2, 4> uv{{{0, 0}, {1, 0}, {1, 1}, {0, 1}}};
    const auto first = vertices.size();
    vertices.resize(count * uv.size());
    for (auto i = first; i < vertices.size(); i += uv.size())
        for (unsigned corner = 0; corner < uv.size(); ++corner)
            vertices[i + corner].uv0 = uv[corner];
}

void repeat_faces(std::vector<std::uint32_t>& indices, unsigned count, unsigned vertices,
                  std::span<const std::uint32_t> faces) {
    // OpenGL's indexed draw count is signed; the indices themselves are 32-bit.
    if (count > std::numeric_limits<std::int32_t>::max() / faces.size())
        throw std::length_error("Snow batch exceeds the indexed draw limit");
    indices.clear();
    indices.reserve(count * faces.size());
    for (unsigned i = 0; i < count; ++i)
        for (auto index : faces) indices.push_back(i * vertices + index);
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
    std::vector<std::uint32_t> indices;
    prepare_quads(vertices_, indices, flakes, {0, 1, 3, 3, 2, 0});
    snow_.mesh = source.renderer.createMesh({.vertices = vertices_, .indices = indices, .dynamic = true,
                                             .debugName = "Course snowfall", .retainUpdates = true, .fixedIndices = true});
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
    renderer.updateMesh(snow_.mesh, std::span(vertices_).first(visible_ * 4), {});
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
    // G 1004f65a registers board, hand and body strips alike. Their
    // transparent snow material must not sort past the solid rider deck.
    draw_.submitInOrder = true;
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

namespace {
// Match the Wobble-rendered palette, not legacy physics depth: painted
// lanes, water, ice and Void can carry nonzero snow fields.
float replacement_depth(const CourseScene& scene, MaterialBlend tile) {
    const auto& palette = scene.ground_surface.palette;
    const auto amount = [&](unsigned id, unsigned weight) {
        return weight ? palette[id].powder * (float(weight) / 255.f) : 0.f;
    };
    return amount(tile.first, tile.first_weight) + amount(tile.second, tile.second_weight);
}

struct PlumeTerrain {
    const HeightField& grid;
    const SnowCover& cover;
    const CourseScene& scene;

    PowderGround ground() const {
        return {this,
                [](const void* context, glm::vec2 p) {
                    const auto& terrain = *static_cast<const PlumeTerrain*>(context);
                    return float(ride_surface_height(terrain.grid, p.x, p.y));
                },
                [](const void* context, glm::vec2 p) {
                    const auto& terrain = *static_cast<const PlumeTerrain*>(context);
                    if (p.x < 0 || p.y < 0 || p.x >= terrain.grid.columns * terrain.grid.spacing ||
                        p.y >= terrain.grid.rows * terrain.grid.spacing) return 0.f;
                    const auto* map = terrain.cover.map;
                    if (!map) return terrain.scene.ground_surface.palette.front().powder;
                    return replacement_depth(terrain.scene, map->sample(
                        material_index(p.x, terrain.cover.inverse_width, map->columns()),
                        material_index(p.y, terrain.cover.inverse_depth, map->rows())));
                }};
    }
};

// dxu/wobble-fx snow/docs/powder/grains.mjs (MIT): flat cuts through a small
// lopsided sphere, rather than randomly pushing in the original twelve points.
const auto& clump_geometry() {
    static const auto shape = [] {
        constexpr float p = 1.61803399f;
        constexpr std::array<glm::vec3, 12> ico{{{-1,p,0}, {1,p,0}, {-1,-p,0}, {1,-p,0},
            {0,-1,p}, {0,1,p}, {0,-1,-p}, {0,1,-p}, {p,0,-1}, {p,0,1}, {-p,0,-1}, {-p,0,1}}};
        constexpr std::array faces{
            0u,11u,5u, 0u,5u,1u, 0u,1u,7u, 0u,7u,10u, 0u,10u,11u, 1u,5u,9u, 5u,11u,4u,
            11u,10u,2u, 10u,7u,6u, 7u,1u,8u, 3u,9u,4u, 3u,4u,2u, 3u,2u,6u, 3u,6u,8u,
            3u,8u,9u, 4u,9u,5u, 2u,4u,11u, 6u,2u,10u, 8u,6u,7u, 9u,8u,1u,
        };
        // One indexed subdivision is enough to resolve the cuts at chase
        // distance; each of the 30 edges shares its midpoint.
        struct {
            std::array<render::Vertex, 42> vertices{};
            std::array<unsigned, std::tuple_size_v<decltype(faces)> * 4> indices{};
        } result;
        unsigned vertex = 0, index = 0;
        for (const auto& at : ico) result.vertices[vertex++].position = at;
        std::array<std::array<unsigned, ico.size()>, ico.size()> edges{};
        const auto midpoint = [&](unsigned a, unsigned b) {
            auto& found = edges[std::min(a, b)][std::max(a, b)];
            if (!found) {
                found = vertex++;
                result.vertices[found].position = ico[a] + ico[b];
            }
            return found;
        };
        for (unsigned i = 0; i < faces.size(); i += 3) {
            const auto a = faces[i], b = faces[i + 1], c = faces[i + 2];
            const auto ab = midpoint(a, b), bc = midpoint(b, c), ca = midpoint(c, a);
            // +Y down reflects the donor's winding.
            for (auto v : {a, ca, ab, ab, bc, b, ca, c, bc, ab, ca, bc}) result.indices[index++] = v;
        }
        // The donor uses Mulberry32 seed 3 for the shared shape. This stream
        // is independent of both the plume's launches and the game RNG.
        std::uint32_t seed = 3;
        const auto random = [&] {
            auto t = seed += 0x6d2b79f5u;
            t = (t ^ (t >> 15)) * (1u | t);
            t ^= t + (t ^ (t >> 7)) * (61u | t);
            return double(t ^ (t >> 14)) * 0x1p-32;
        };
        std::array<glm::vec4, 13> cuts;
        for (auto& cut : cuts) {
            const double u = random() * 2 - 1, a = random() * 6.283, xz = std::sqrt(1 - u * u);
            cut = glm::vec4(xz * std::cos(a), -u, xz * std::sin(a), .62 + .34 * random());
        }
        for (auto& corner : result.vertices) {
            const auto direction = glm::normalize(corner.position) * glm::vec3(1, -1, 1);
            float reach = 1;
            for (const auto& cut : cuts) {
                const float facing = glm::dot(direction, glm::vec3(cut));
                if (facing > .1f) reach = std::min(reach, cut.w / facing);
            }
            corner.position = direction * reach * glm::vec3(1.f, .8f, .9f);
            corner.normal = glm::vec3(0);
        }
        for (unsigned i = 0; i < result.indices.size(); i += 3) {
            auto& a = result.vertices[result.indices[i]];
            auto& b = result.vertices[result.indices[i + 1]];
            auto& c = result.vertices[result.indices[i + 2]];
            const auto normal = glm::cross(b.position - a.position, c.position - a.position);
            a.normal += normal;
            b.normal += normal;
            c.normal += normal;
        }
        for (auto& corner : result.vertices) corner.normal = glm::normalize(corner.normal);
        return result;
    }();
    return shape;
}

constexpr unsigned grain_mask_size = 32;
const auto& grain_mask() {
    static const auto pixels = [] {
        std::array<std::uint8_t, grain_mask_size * grain_mask_size * 4> rgba;
        for (unsigned y = 0; y < grain_mask_size; ++y) {
            for (unsigned x = 0; x < grain_mask_size; ++x) {
                const auto p = 2.f * (glm::vec2(x, y) + .5f) / float(grain_mask_size) - 1.f;
                const auto i = (y * grain_mask_size + x) * 4;
                const auto mask = std::uint8_t(255.f * (1.f - glm::smoothstep(.35f, 1.f, glm::dot(p, p))) + .5f);
                rgba[i] = rgba[i + 1] = rgba[i + 2] = rgba[i + 3] = mask;
            }
        }
        return rgba;
    }();
    return pixels;
}

struct PlumeView {
    const CourseScene& scene;
    const render::SceneParams& lighting;
    glm::mat3 eye_from_world, world_from_eye;
    std::array<glm::vec4, 6> planes;
    float focal_pixels, near_plane, far_plane;
    glm::vec2 screen_half;
    glm::vec3 sun;
    glm::vec2 sun_heading;

    explicit PlumeView(const CourseScene& course)
        : scene(course), lighting(course.lighting), eye_from_world(lighting.view),
          world_from_eye(glm::transpose(eye_from_world)), focal_pixels(course.projection_pixels * .5f),
          near_plane(lighting.projection[3][2] / (lighting.projection[2][2] - 1.f)),
          far_plane(-lighting.projection[3][2] / (-lighting.projection[2][2] - 1.f)),
          screen_half(focal_pixels / glm::vec2(lighting.projection[0][0], lighting.projection[1][1])),
          sun(-lighting.sun.direction), sun_heading(glm::normalize(glm::vec2(sun.x, sun.z) + 1e-4f)) {
        const auto rows = glm::transpose(lighting.projection * lighting.view);
        for (unsigned i = 0; i < 3; ++i) {
            planes[i * 2] = rows[3] + rows[i];
            planes[i * 2 + 1] = rows[3] - rows[i];
        }
        for (auto& plane : planes) plane /= glm::length(glm::vec3(plane));
    }

    bool visible(glm::vec3 center, float radius) const {
        for (const auto& plane : planes)
            if (glm::dot(plane, glm::vec4(center, 1)) < -radius) return false;
        return true;
    }

    glm::vec3 dust_light(glm::vec3 position, float toward) const {
        // Henyey–Greenstein air scattering. Sky is installed ambient light;
        // only the amount of direct sunlight depends on direction.
        constexpr float forward = .66f;
        const float g = 1 + forward * forward - 2 * forward * toward;
        const float phase = std::min(1.1f, (1 - forward * forward) / (g * std::sqrt(g)) * .105f + .07f);
        constexpr auto warmth = .62f * glm::vec3(.92f, .95f, 1.05f) + .38f * glm::vec3(1.04f, .87f, .64f);
        return add_particle_lights(lighting, position, lighting.ambient * 1.05f + lighting.sun.color * warmth * phase);
    }
};

// Where one launch's flight can carry its snow (kernels/snow_plume.comp).
std::pair<glm::vec3, glm::vec3> grain_flight(const PowderPlume::Launch& launch) {
    // Drag leaves at most the heaviest grain's .62 s of the launch velocity.
    const auto far = launch.position + .62f * launch.velocity;
    return {glm::min(launch.position, far), glm::max(launch.position, far)};
}

std::pair<glm::vec3, glm::vec3> clump_flight(const PowderPlume::Launch& launch) {
    constexpr float flight = 18 * .085f, gravity = 8.6f; // clump_steps of clump_step
    auto far = launch.position + .94f * flight * launch.velocity;
    far.y += .5f * gravity * flight * flight;
    auto low = glm::min(launch.position, far), high = glm::max(launch.position, far);
    // +Y down: a rising path tops out at its apex.
    const float apex = std::clamp(-.94f * launch.velocity.y / gravity, 0.f, flight);
    low.y = std::min(low.y, launch.position.y + apex * (.94f * launch.velocity.y + .5f * gravity * apex));
    // It rests on the current snow, which its last probe can miss by a little.
    return {low - 1.f, high + 1.f};
}

// Whether any clump in this box can pass the kernel's frustum test.
bool clumps_reach(const PlumeView& view, glm::vec3 low, glm::vec3 high) {
    const auto centre = (low + high) * .5f, half = (high - low) * .5f;
    return std::ranges::all_of(view.planes, [&](const glm::vec4& plane) {
        const glm::vec3 normal(plane);
        return glm::dot(normal, centre) + plane.w + glm::dot(glm::abs(normal), half) >= -.05f; // the largest clump
    });
}

// The same for grain quads launched in this box, `elapsed` seconds old at most.
bool grains_reach(const PlumeView& view, glm::vec3 low, glm::vec3 high, float speed, float elapsed,
                  glm::vec3 wind) {
    // Wind carries at most .73 of itself, a grain sinks at most 1.354 m/s and
    // the two swirls move it less than .5 m.
    const auto drift = glm::vec3(wind.x, 0, wind.z) * (.73f * elapsed);
    low += glm::min(drift, glm::vec3(0)) - .5f;
    high += glm::max(drift, glm::vec3(0)) + .5f;
    high.y += 1.354f * elapsed;
    const auto centre = (low + high) * .5f - view.lighting.cameraPosition, half = (high - low) * .5f;
    const auto ahead = -view.world_from_eye[2];
    const float depth = glm::dot(ahead, centre), spread = glm::dot(glm::abs(ahead), half);
    if (depth + spread < view.near_plane || depth - spread > view.far_plane) return false;
    // A quad reaches in from off screen by its smear over the exposure and its
    // disc, both largest at the nearest depth.
    const float exposure = (speed + .73f * glm::length(wind) + 1.354f) / 90;
    const float nearest = std::max(depth - spread, view.near_plane), focal = view.focal_pixels;
    if (!(nearest > 3 * exposure)) return true;
    const float smear = exposure / (nearest - exposure);
    const float width = .6f * (std::max(.0031f * focal / nearest, 2.3f * view.screen_half.y / 1350) +
                               std::min(90.f, std::max(.25f, 1 / nearest) * .008f * focal));
    const auto edge = (view.screen_half + smear * focal + 2 * width + 2.f) / ((1 - smear) * focal);
    for (const auto side : {glm::vec3(1, 0, edge.x), glm::vec3(-1, 0, edge.x), glm::vec3(0, 1, edge.y),
                            glm::vec3(0, -1, edge.y)}) {
        const auto normal = view.world_from_eye * side;
        if (glm::dot(normal, centre) - glm::dot(glm::abs(normal), half) > 0) return false;
    }
    return true;
}

// kernels/snow_plume.comp, std430.
struct PlumeFrame {
    glm::mat4 view;
    glm::vec4 camera, lens, sun, sun_colour, ambient, drift, snow_window, spacing, displaceable, cover, refill;
    std::array<glm::vec4, 6> planes;
    glm::uvec4 size, shadow, ground, cover_size;
    struct Lamp { glm::vec4 position_range, colour; };
    std::array<Lamp, 8> lamps;
};
static_assert(sizeof(PlumeFrame) == 64 + 21 * 16 + 8 * 32);
} // namespace

std::shared_ptr<detail::PlumeScene> detail::PlumeScene::of(render::IRenderer& renderer, const CourseScene& scene,
                                                         const HeightField& terrain, const SnowCover& cover) {
    if (auto shared = scene.airborne_snow.lock()) return shared;
    auto shared = std::make_shared<PlumeScene>(renderer, scene, terrain, cover);
    scene.airborne_snow = shared;
    return shared;
}

detail::PlumeScene::PlumeScene(render::IRenderer& renderer, const CourseScene& scene, const HeightField& terrain,
                               const SnowCover& cover)
    : renderer_(&renderer), compute_(renderer.compute()), place_kernel_(compute_->kernel("snow_plume:SUM")),
      grain_kernels_{compute_->kernel("snow_plume:GRAINS"), compute_->kernel("snow_plume:GRAINS_OUT")},
      clump_kernels_{compute_->kernel("snow_plume:CLUMPS"), compute_->kernel("snow_plume:CLUMPS_OUT")} {
    if (!place_kernel_ || !grain_kernels_[0] || !grain_kernels_[1] || !clump_kernels_[0] || !clump_kernels_[1])
        throw std::runtime_error("Cannot build the airborne snow kernels");
    const auto mesh = [&](std::span<const std::uint32_t> indices, const char* label) {
        const auto handle = renderer.createMesh({.indices = indices, .debugName = label});
        if (!handle) throw std::runtime_error(std::string("Cannot upload ") + label);
        return handle;
    };
    frame_ = create(sizeof(PlumeFrame), {}, "Airborne snow frame");

    grain_item_.mesh = mesh(dust_corners, "Wobble snow grains");
    grain_item_.indexCount = dust_corners.size();
    const auto disc = renderer.createTexture({
        .width = grain_mask_size, .height = grain_mask_size, .filter = render::Filter::Linear,
        .wrapU = render::Wrap::Clamp, .wrapV = render::Wrap::Clamp, .generateMips = false,
        .pixels = grain_mask(), .debugName = "Wobble grain coverage",
    });
    if (!disc) throw std::runtime_error("Cannot upload Wobble grain coverage");
    auto& grain = grain_item_.material;
    grain.baseTexture = disc;
    grain.lit = grain.depthWrite = false;
    grain.cull = render::CullMode::None;
    grain.blend = render::BlendMode::Premultiplied;
    grain.fog = render::FogMode::None;

    const auto& shape = clump_geometry();
    std::vector<std::uint32_t> indices;
    repeat_faces(indices, PowderPlume::rider_clumps, shape.vertices.size(), shape.indices);
    clump_item_.mesh = mesh(indices, "Wobble snow clumps");
    clump_item_.material.lit = false;
    clump_item_.material.cull = render::CullMode::None;
    shape_ = create(sizeof(shape.vertices), std::as_bytes(std::span(shape.vertices)), "Wobble clump shape");

    // Upstream gradient noise, with its directions quantised into a table.
    std::array<glm::vec2, 1024> gradients;
    for (unsigned i = 0; i < gradients.size(); ++i) {
        const float angle = i * (2 * std::numbers::pi_v<float> / gradients.size());
        gradients[i] = {std::cos(angle), std::sin(angle)};
    }
    gradients_ = create(sizeof(gradients), std::as_bytes(std::span(gradients)), "Snow swirl gradients");

    upload_terrain(scene, terrain);
    upload_shadows(scene);
    upload_cover(scene, cover);
    // Room for the largest patch of displaced ground: two faces a cell of the
    // snow window, and half as many again for seams.
    const float stride = scene.ground_surface.step;
    const auto patch = powder_patch(0, stride, {0, 0, PowderField::extent, PowderField::extent},
                                    {0, 0, 1.f / PowderField::extent, 0});
    const auto cells = unsigned((patch.bounds.z - patch.bounds.x) / stride) + 1;
    reserve_faces(3 * cells * cells, patch.divisions);
}

detail::PlumeScene::~PlumeScene() {
    if (renderer_->deviceLost()) return;
    for (auto handle : {frame_, gradients_, shape_, terrain_.buffer, shadow_grid_.buffer, shadow_map_.buffer,
                        cover_.buffer, faces_.buffer, pool_.buffer})
        if (handle) compute_->destroyBuffer(handle);
    for (auto handle : {grain_item_.mesh, clump_item_.mesh}) renderer_->destroyMesh(handle);
}

render::BufferHandle detail::PlumeScene::create(std::size_t bytes, std::span<const std::byte> data,
                                                const char* label) const {
    const auto handle = compute_->createBuffer({.bytes = bytes, .data = data, .debugName = label});
    if (!handle) throw std::runtime_error(std::string("Cannot create ") + label);
    return handle;
}

void detail::PlumeScene::upload(Store& store, std::span<const std::byte> bytes, const char* label) {
    if (bytes.size() > store.capacity || !store.buffer) {
        if (store.buffer) compute_->destroyBuffer(store.buffer);
        store.capacity = std::max<std::size_t>(16, (bytes.size() + 3) & ~std::size_t(3));
        store.buffer = create(store.capacity, {}, label);
    }
    if (!bytes.empty()) compute_->updateBuffer(store.buffer, 0, bytes);
}

void detail::PlumeScene::upload_terrain(const CourseScene& scene, const HeightField& terrain) {
    terrain_source_ = &terrain;
    upload(terrain_, std::as_bytes(std::span(terrain.heights)), "Snow terrain heights");
    shadow_grid_source_ = scene.shadow_grid;
    if (scene.shadow_grid && scene.shadow_grid != &terrain)
        upload(shadow_grid_, std::as_bytes(std::span(scene.shadow_grid->heights)), "Snow shadow heights");
}

void detail::PlumeScene::upload_shadows(const CourseScene& scene) {
    const auto samples = scene.trail_shadows.samples();
    shadow_map_source_ = samples.data();
    std::vector<std::uint32_t> words((samples.size() + 3) / 4);
    if (!samples.empty()) std::memcpy(words.data(), samples.data(), samples.size());
    upload(shadow_map_, std::as_bytes(std::span(words)), "Snow shadow map");
}

void detail::PlumeScene::upload_cover(const CourseScene& scene, const SnowCover& cover) {
    cover_source_ = cover.map;
    std::vector<float> depths;
    if (const auto* map = cover.map) {
        depths.reserve(std::size_t(map->columns()) * map->rows());
        for (unsigned row = 0; row < map->rows(); ++row)
            for (unsigned column = 0; column < map->columns(); ++column)
                depths.push_back(replacement_depth(scene, map->sample(column, row)));
    }
    upload(cover_, std::as_bytes(std::span(depths)), "Snow cover depths");
}

void detail::PlumeScene::reserve_faces(std::size_t faces, unsigned rows) {
    face_capacity_ = unsigned(faces);
    face_rows_ = rows;
    // A face has at most `rows` rows of triangles and rows squared of them.
    const std::size_t words = 5 * std::size_t(rows) + 9 * std::size_t(rows) * rows;
    upload(faces_, {}, "Displaced snow faces");
    upload(pool_, {}, "Displaced snow triangles");
    const auto grow = [&](Store& store, std::size_t bytes, const char* label) {
        if (bytes <= store.capacity) return;
        compute_->destroyBuffer(store.buffer);
        store.capacity = bytes;
        store.buffer = create(bytes, {}, label);
    };
    grow(faces_, faces * sizeof(Face), "Displaced snow faces");
    grow(pool_, faces * words * sizeof(std::uint32_t), "Displaced snow triangles");
    slots_.clear();
    faces_sent_.clear();
    free_slots_.resize(faces);
    for (std::size_t i = 0; i < faces; ++i) free_slots_[i] = std::uint32_t(faces - 1 - i);
}

void detail::PlumeScene::upload_ground(const PowderGeometry& ground) {
    const auto faces = ground.faces();
    const unsigned rows = faces.empty() ? face_rows_ : faces.front().strip_end - faces.front().strip_first;
    if (&ground != ground_ || rows != face_rows_ || faces.size() > face_capacity_)
        reserve_faces(faces.size() > face_capacity_ ? 2 * faces.size() : face_capacity_, rows);
    ground_ = &ground;
    ground_revision_ = ground.revision();
    face_count_ = unsigned(faces.size());

    // Give up the slots of faces that left the patch before taking new ones.
    ++ground_generation_;
    for (const auto& face : faces)
        if (const auto slot = slots_.find(face.subdivision); slot != slots_.end())
            slot->second.seen = ground_generation_;
    std::erase_if(slots_, [&](const auto& entry) {
        if (entry.second.seen == ground_generation_) return false;
        free_slots_.push_back(entry.second.index);
        return true;
    });
    const std::size_t words = 5 * std::size_t(rows) + 9 * std::size_t(rows) * rows;
    const auto strips = ground.strips();
    const auto bits = [](float value) { return std::bit_cast<std::uint32_t>(value); };
    face_records_.clear();
    for (const auto& face : faces) {
        const auto [entry, fresh] = slots_.try_emplace(face.subdivision);
        if (fresh) {
            entry->second = {free_slots_.back(), ground_generation_};
            free_slots_.pop_back();
            packed_.clear();
            for (auto s = face.strip_first; s < face.strip_end; ++s) {
                const auto& strip = strips[s];
                for (int i = 0; i < 4; ++i) packed_.push_back(bits(strip.bounds[i]));
                packed_.push_back((strip.index_end - face.index_first) / 3);
            }
            for (auto i = face.index_first; i < strips[face.strip_end - 1].index_end; ++i) {
                const auto& corner = ground.vertices[ground.indices[i]];
                packed_.insert(packed_.end(),
                               {bits(corner.position.x), bits(corner.position.z), bits(corner.uv1.x)});
            }
            compute_->updateBuffer(pool_.buffer, entry->second.index * words * sizeof(std::uint32_t),
                                   std::as_bytes(std::span(packed_)));
        }
        face_records_.push_back({face.bounds, face.prefix_right, entry->second.index, {}});
    }
    const auto records = std::as_bytes(std::span(face_records_));
    if (!records.empty() && !std::ranges::equal(records, std::as_bytes(std::span(faces_sent_)))) {
        compute_->updateBuffer(faces_.buffer, 0, records);
        faces_sent_ = face_records_;
    }
}

void detail::PlumeScene::update(const CourseScene& scene, const HeightField& terrain, const SnowCover& cover,
                                glm::vec3 wind) {
    // Loaded with the course; only a recording seen without its ride's
    // materials brings another map later.
    if (&terrain != terrain_source_ || scene.shadow_grid != shadow_grid_source_) upload_terrain(scene, terrain);
    if (scene.trail_shadows.samples().data() != shadow_map_source_) upload_shadows(scene);
    if (cover.map != cover_source_) upload_cover(scene, cover);

    const bool displaced = scene.snow_ground && scene.snow_field && scene.snow_contacts;
    const auto* ground = displaced ? scene.snow_ground->powder_mesh() : nullptr;
    if (ground && (ground != ground_ || ground->revision() != ground_revision_)) upload_ground(*ground);

    const PlumeView view(scene);
    const auto& lighting = view.lighting;
    const auto& shadow_grid = scene.shadow_grid ? *scene.shadow_grid : terrain;
    const bool shadows = scene.volumetric_shadows && scene.shadow_grid;
    const auto* map = cover.map;
    // Include the linear filter's half texel beyond each active snow cell.
    constexpr float apron = .5f * PowderField::extent / PowderField::size;
    // scene.snow_refill is metres a second; a tick is 10 ms.
    const double refill = scene.snow_refill * 10.;
    PlumeFrame frame{
        .view = lighting.view,
        .camera = glm::vec4(lighting.cameraPosition, view.focal_pixels),
        .lens = {view.near_plane, view.far_plane, view.screen_half.x, view.screen_half.y},
        // A grain sinks at most .30 + 1.7 * .62 m/s and drifts no faster than the wind.
        .sun = glm::vec4(view.sun, 1.36f + 1.01f * glm::length(wind)),
        .sun_colour = glm::vec4(lighting.sun.color, shadows ? 1.f : 0.f),
        .ambient = glm::vec4(lighting.ambient, 0),
        .drift = {wind.x, wind.z, view.sun_heading.x, view.sun_heading.y},
        .snow_window = glm::vec4(glm::vec3(lighting.snowWindow), displaced ? 1.f : 0.f),
        .spacing = {1.f / terrain.spacing, terrain.spacing, 1.f / shadow_grid.spacing, 0},
        .displaceable = scene.snow_bounds + glm::vec4(-apron, -apron, apron, apron),
        .cover = {cover.inverse_width, cover.inverse_depth, scene.ground_surface.palette.front().powder, 0},
        .refill = {float(refill), float(refill - double(float(refill))), 0, 0},
        .planes = view.planes,
        .size = {terrain.columns, terrain.rows, shadow_grid.columns, shadow_grid.rows},
        .shadow = {scene.trail_shadows.width(), scene.trail_shadows.height(),
                   scene.trail_shadows.samples().empty() ? 0u : 1u,
                   std::min<std::size_t>(lighting.points.size(), std::tuple_size_v<decltype(PlumeFrame::lamps)>)},
        .ground = {ground ? face_count_ : 0,
                   5 * face_rows_ + 9 * face_rows_ * face_rows_, face_rows_, 0},
        .cover_size = {map ? map->columns() : 0, map ? map->rows() : 0, 0, 0},
        .lamps = {},
    };
    for (unsigned i = 0; i < frame.shadow.w; ++i) {
        const auto& lamp = lighting.points[i];
        frame.lamps[i] = {glm::vec4(lamp.position, lamp.range), glm::vec4(lamp.color, 0)};
    }
    const auto bytes = std::as_bytes(std::span(&frame, 1));
    if (std::ranges::equal(bytes, frame_sent_)) return;
    frame_sent_.assign(bytes.begin(), bytes.end());
    compute_->updateBuffer(frame_, 0, bytes);
}

void detail::PlumeScene::dispatch(bool grains, Pass pass, const Rider& rider, glm::uvec4 range, unsigned groups,
                                  render::TextureHandle snow_field) const {
    const std::array buffers{
        frame_, rider.launches, terrain_.buffer,
        shadow_grid_source_ && shadow_grid_source_ != terrain_source_ ? shadow_grid_.buffer : terrain_.buffer,
        shadow_map_.buffer, faces_.buffer, pool_.buffer, rider.vertices, gradients_, shape_, cover_.buffer,
        rider.body, rider.posed, rider.groups, rider.command};
    const std::array textures{snow_field};
    const std::array constants{range, glm::uvec4(rider.ticks, rider.capsules, 0)};
    const auto kernel = pass == Pass::place ? place_kernel_
                                            : (grains ? grain_kernels_ : clump_kernels_)[pass == Pass::write];
    compute_->dispatch(kernel, buffers, textures, std::as_bytes(std::span(constants)), {groups, 1, 1});
}

detail::PlumePieces::~PlumePieces() {
    if (!renderer_ || renderer_->deviceLost()) return;
    for (const auto* pieces : {&grains_, &clumps_})
        for (auto handle : {pieces->launches, pieces->posed, pieces->groups, pieces->item.vertices,
                            pieces->item.indirect})
            if (handle) scene_->compute().destroyBuffer(handle);
    if (body_) scene_->compute().destroyBuffer(body_);
}

std::span<const render::Vertex> detail::PlumePieces::clump_shape() { return clump_geometry().vertices; }

detail::PlumePieces::Counts detail::PlumePieces::drawn() const {
    const auto word = [&](const Pieces& pieces, unsigned at) {
        std::uint32_t value = 0;
        if (!scene_->compute().readBuffer(pieces.item.indirect, at * sizeof(value),
                                          std::as_writable_bytes(std::span(&value, 1))))
            throw std::runtime_error("Cannot read the drawn snow back");
        return value;
    };
    return {submitted_.clumps ? word(clumps_, 0) / unsigned(clump_geometry().indices.size()) : 0u,
            submitted_.grains ? word(grains_, 1) : 0u};
}

void detail::PlumePieces::create(render::IRenderer& renderer, const PowderPlume& plume, const CourseScene& scene,
                                 const HeightField& terrain, const SnowCover& cover) {
    renderer_ = &renderer;
    scene_ = PlumeScene::of(renderer, scene, terrain, cover);
    const auto buffer = [&](render::BufferDesc desc) {
        const auto handle = scene_->compute().createBuffer(desc);
        if (!handle) throw std::runtime_error("Cannot create " + desc.debugName);
        return handle;
    };
    const std::size_t grains = plume.grain_capacity(), clumps = plume.clump_capacity();
    const auto groups = [&](std::size_t launches) {
        return (launches + PlumeScene::group_size - 1) / PlumeScene::group_size * sizeof(std::uint32_t);
    };
    // VkDrawIndexedIndirectCommand; the SUM pass writes the one count in it.
    const std::array<std::uint32_t, 5> grain_command{unsigned(dust_corners.size()), 0, 0, 0, 0},
        clump_command{0, 1, 0, 0, 0};
    grains_.item = scene_->grain_item();
    grains_.launches = buffer({.bytes = grains * sizeof(PowderPlume::Launch), .debugName = "Wobble grain launches"});
    grains_.posed = buffer({.bytes = grains * sizeof(render::Vertex), .debugName = "Wobble posed grains"});
    grains_.groups = buffer({.bytes = groups(grains), .debugName = "Wobble grain places"});
    grains_.item.vertices = buffer(
        {.bytes = grains * sizeof(render::Vertex), .vertices = true, .debugName = "Wobble grain instances"});
    grains_.item.indirect = buffer({.bytes = sizeof(grain_command), .data = std::as_bytes(std::span(grain_command)),
                                    .indirect = true, .debugName = "Wobble grain draw"});
    clumps_.item = scene_->clump_item();
    clumps_.launches = buffer({.bytes = clumps * sizeof(PowderPlume::Launch), .debugName = "Wobble clump launches"});
    clumps_.posed = buffer({.bytes = clumps * 32, .debugName = "Wobble posed clumps"}); // the kernel's Pose
    clumps_.groups = buffer({.bytes = groups(clumps), .debugName = "Wobble clump places"});
    clumps_.item.vertices = buffer({.bytes = clumps * clump_shape().size() * sizeof(render::Vertex),
                                    .vertices = true, .debugName = "Wobble clump vertices"});
    clumps_.item.indirect = buffer({.bytes = sizeof(clump_command), .data = std::as_bytes(std::span(clump_command)),
                                    .indirect = true, .debugName = "Wobble clump draw"});
    body_ = buffer({.bytes = sizeof(body_sent_), .debugName = "Rider capsules in the spray"});
}

void detail::PlumePieces::mirror(Pieces& pieces, std::span<const PowderPlume::Launch> ring, std::uint64_t launched,
                                 unsigned resets, unsigned capacity, bool grains) {
    if (resets != pieces.resets) {
        pieces.uploaded = 0;
        pieces.bounds.clear();
    }
    pieces.resets = resets;
    // Launch n sits in slot n % capacity: send those not mirrored yet, at most one ring.
    const auto fresh = std::size_t(std::min<std::uint64_t>(launched - pieces.uploaded, ring.size()));
    pieces.uploaded = launched;
    if (!fresh) return;
    const auto first = std::size_t((launched - fresh) % capacity);
    const auto head = std::min(fresh, capacity - first);
    pieces.bounds.resize((ring.size() + bound_launches - 1) / bound_launches);
    const auto send = [&](std::size_t slot, std::size_t count) {
        scene_->compute().updateBuffer(pieces.launches, slot * sizeof(PowderPlume::Launch),
                                       std::as_bytes(ring.subspan(slot, count)));
        // Bound anew the stretches written, over all the ring holds of them now.
        for (auto block = slot / bound_launches; block * bound_launches < slot + count; ++block) {
            const auto begin = block * bound_launches;
            const auto launches = ring.subspan(begin, std::min(bound_launches, ring.size() - begin));
            constexpr float far = std::numeric_limits<float>::max();
            Bound bound{glm::vec3(far), glm::vec3(-far), 0, std::numeric_limits<std::uint32_t>::max(), 0};
            for (const auto& launch : launches) {
                const auto [low, high] = grains ? grain_flight(launch) : clump_flight(launch);
                bound.low = glm::min(bound.low, low);
                bound.high = glm::max(bound.high, high);
                bound.speed = std::max(bound.speed, glm::dot(launch.velocity, launch.velocity));
                bound.first = std::min(bound.first, launch.tick);
                bound.last = std::max(bound.last, launch.tick);
            }
            bound.speed = std::sqrt(bound.speed);
            pieces.bounds[block] = bound;
        }
    };
    send(first, head);
    if (fresh > head) send(0, fresh - head);
}

detail::PlumePieces::Counts detail::PlumePieces::prepare(const PowderPlume& plume, const CourseScene& scene,
                                                         const HeightField& terrain, const SnowCover& cover,
                                                         std::size_t picture_tick, const RiderBodyTick* body) {
    submitted_ = {};
    mirror(grains_, plume.grains(), plume.grains_launched(), plume.resets(), plume.grain_capacity(), true);
    mirror(clumps_, plume.clumps(), plume.clumps_launched(), plume.resets(), plume.clump_capacity(), false);
    // A ring none of whose live launches can reach the view costs nothing.
    const PlumeView view(scene);
    const auto now = plume.now();
    // A clump lies at most 240 s, a grain lives less than 4.5 s.
    if (std::ranges::any_of(clumps_.bounds, [&](const Bound& bound) {
            return bound.first < now && bound.last + std::size_t(24000) >= now &&
                   clumps_reach(view, bound.low, bound.high);
        }))
        submitted_.clumps = plume.clumps().size();
    const auto ranges = plume.visible_grain_ranges();
    if (scene.projection_pixels > 0 && std::ranges::any_of(grains_.bounds, [&](const Bound& bound) {
            return bound.first < now && bound.last + std::size_t(449) >= now &&
                   grains_reach(view, bound.low, bound.high, bound.speed,
                                std::min(4.5f, float(now - bound.first) * .01f), plume.wind());
        }))
        for (const auto range : ranges) submitted_.grains += range.size();
    if (!submitted_.clumps && !submitted_.grains) return submitted_;

    scene_->update(scene, terrain, cover, plume.wind());
    PlumeScene::Rider rider{.body = body_, .ticks = {now, picture_tick}};
    if (body) {
        std::array<Capsule, body_parts> capsules;
        for (unsigned i = 0; i < body_parts; ++i) {
            const auto& part = body->now[i];
            capsules[i] = {glm::vec4(part.from, part.radius), glm::vec4(part.to, 0)};
        }
        const auto bytes = std::as_bytes(std::span(capsules));
        if (!std::ranges::equal(bytes, std::as_bytes(std::span(body_sent_)))) {
            body_sent_ = capsules;
            scene_->compute().updateBuffer(body_, 0, bytes);
        }
        rider.capsules = body_parts;
    }
    // The grains' two stretches of the ring, in storage order: the blending order.
    glm::uvec4 grain_range(0);
    for (unsigned i = 0; i < ranges.size(); ++i)
        if (!ranges[i].empty())
            grain_range[2 * i] = ranges[i].data() - plume.grains().data(), grain_range[2 * i + 1] = ranges[i].size();
    using Pass = PlumeScene::Pass;
    for (const auto pass : {Pass::pose, Pass::place, Pass::write}) {
        for (const bool grains : {false, true}) {
            const unsigned launches = grains ? submitted_.grains : submitted_.clumps;
            if (!launches) continue;
            const auto& pieces = grains ? grains_ : clumps_;
            rider.launches = pieces.launches;
            rider.posed = pieces.posed;
            rider.groups = pieces.groups;
            rider.vertices = pieces.item.vertices;
            rider.command = pieces.item.indirect;
            const unsigned groups = (launches + PlumeScene::group_size - 1) / PlumeScene::group_size;
            auto range = grains ? grain_range : glm::uvec4(0, launches, 0, 0);
            // SUM writes the grains' instance count or the clumps' index count.
            if (pass == Pass::place)
                range = {groups, grains ? 1 : 0, grains ? 1 : unsigned(clump_geometry().indices.size()), 0};
            scene_->dispatch(grains, pass, rider, range, pass == Pass::place ? 1 : groups, scene.snow_field);
        }
        scene_->compute().barrier();
    }
    grains_.item.quadInstances = submitted_.grains; // the particle layout; the command counts them
    return submitted_;
}

void BoardEffects::PlumeMesh::create(render::IRenderer& renderer, const char* label,
                                     std::span<const std::uint32_t> indices) {
    index_capacity = indices.size();
    item.mesh = renderer.createMesh({.vertices = vertices, .indices = indices, .dynamic = true,
                                     .debugName = label, .retainUpdates = true, .fixedIndices = true});
    if (!item.mesh) throw std::runtime_error(std::string("Cannot upload ") + label);
}

void BoardEffects::PlumeMesh::submit(render::IRenderer& renderer, std::size_t vertex_count, std::size_t index_count) {
    if (!index_count) return;
    if (vertex_count > vertices.size() || index_count > index_capacity)
        throw std::logic_error("Snow plume draw exceeds its mesh capacity");
    item.indexCount = std::uint32_t(index_count);
    renderer.updateMesh(item.mesh, std::span(vertices).first(vertex_count), {});
    renderer.draw(item);
}

void BoardEffects::load_plume(const CourseSource& source, float wind, PowderPlume::Detail detail) {
    plume_.emplace(wind, -scene_->lighting.sun.direction, detail);
    pieces_.create(source.renderer, *plume_, *scene_, source.grid, source.cover);
    mist_.vertices.reserve(4 * PowderPlume::max_mist);
    size_dust_vertices(mist_.vertices, 1);
    std::vector<std::uint32_t> indices;
    repeat_faces(indices, PowderPlume::max_mist, 4, dust_corners);
    auto& material = mist_.item.material;
    material.baseTexture = source.textures.texture("data/snow_effect/particles/gfx/particle.tga", "8888");
    material.lit = material.depthWrite = false;
    material.blend = render::BlendMode::AlphaBlend;
    material.cull = render::CullMode::None;
    mist_.create(source.renderer, "Wobble snow dust", indices);
}

PowderContact BoardEffects::plume_contact(const HeightField& grid, const BoardFrame& board, const TrackPoint& body,
                                         glm::vec3 velocity, bool airborne, const DeckSnowContact* support) const {
    PowderContact contact{.velocity = velocity, .airborne = airborne};
    if (airborne) return contact;
    const auto axes = board_axes(board);
    // The contact flag includes solid scenery strikes. Check that the
    // board's probe really approached the snow before projecting the edge.
    if (!support && !near_snow(grid, body, axes[2])) return contact;
    const auto edge = dust_probe(grid, board.position, velocity, axes, board_half_extent_,
                                 board_slip(grid, body, velocity, axes[2]));
    contact.center = support ? support->point : board.position;
    contact.center.y = float(ride_surface_height(grid, contact.center.x, contact.center.z));
    contact.edge = glm::mix(contact.center, edge.position, .25f + .75f * std::abs(edge.cant));
    contact.edge.y = float(ride_surface_height(grid, contact.edge.x, contact.edge.z));
    contact.up = ride_surface_normal(grid, contact.center.x, contact.center.z);
    const auto along = axes[2] - glm::dot(axes[2], contact.up) * contact.up;
    const float length_sq = glm::dot(along, along);
    if (length_sq > 1e-6f) contact.deck_half_length = along * (board_half_extent_.y / std::sqrt(length_sq));
    // Disc with the same area as the actual board's contact footprint.
    contact.radius = std::sqrt(4 * board_half_extent_.x * board_half_extent_.y / std::numbers::pi_v<float>);
    return contact;
}

void BoardEffects::step_plume(const HeightField& grid, const SnowCover& cover, const BoardFrame& board,
                              const TrackPoint& body, glm::vec3 velocity, bool airborne, const RiderBodyTick* rider,
                              std::span<const BodyImprint> imprints, const DeckSnowContact* support) {
    plume_grid_ = &grid;
    plume_cover_ = &cover;
    const PlumeTerrain terrain{grid, cover, *scene_};
    plume_->step(terrain.ground(), plume_contact(grid, board, body, velocity, airborne, support), rider, imprints);
    if (rider) plume_body_ = *rider;
    else plume_body_.reset();
    ++next_sample_;
}

void BoardEffects::seek_plume(const HeightField& grid, const SnowCover& cover, const PoseSampler& rig,
                              const Trajectory& recording, std::size_t tick, RecordedBody* rider) {
    plume_grid_ = &grid;
    plume_cover_ = &cover;
    const PlumeTerrain terrain{grid, cover, *scene_};
    const auto count = recording.points.size();
    const auto last = std::min(tick, count - 1);
    const auto board_contact = [&](std::size_t sample) {
        if (sample == 0) return PowderContact{}; // no preceding movement sample
        if (recording_cut(recording.points, sample - 1)) {
            plume_->break_contact();
            return PowderContact{};
        }
        const auto velocity = replay_velocity(recording.points, sample - 1);
        if (recording.no_contact.at(sample)) return PowderContact{.velocity = velocity, .airborne = true};
        if (glm::dot(velocity, velocity) == 0 && !recording.no_contact.at(sample - 1))
            return PowderContact{}; // countdown/held last pose, not a stopped landing
        // The visible deck takes the destination's heading, but its
        // translation is the displayed cursor, not either board publication.
        const auto placement = RecordedRig::after(count, sample);
        auto board = rig.published_board(recording, placement);
        const auto& origin = recording.points[*placement.placement];
        const auto& body = recording.points[sample];
        board.position += glm::vec3(body.x - origin.x, body.y - origin.y, body.z - origin.z);
        return plume_contact(grid, board, body, velocity, false);
    };
    plume_->seek(terrain.ground(), last, [&](std::size_t sample) {
        const auto contact = board_contact(sample);
        if (!rider) return PowderInput(contact);
        const auto body = rider->tick(sample);
        return PowderInput(contact, body, body_imprints(body, grid, cover));
    });
    if (rider) plume_body_ = rider->tick(last);
    else plume_body_.reset();
}

void BoardEffects::draw_plume(render::IRenderer& renderer, BoardEffectStats& stats) {
    if (!plume_grid_ || !next_sample_) return;
    // Only the picture sees the current snow field. Launches and the
    // deterministic 100 Hz plume history must not depend on when we draw.
    pieces_.prepare(*plume_, *scene_, *plume_grid_, *plume_cover_, next_sample_ - 1,
                    plume_body_ ? &*plume_body_ : nullptr);
    pieces_.draw_clumps();

    if (!plume_->flow_observed()) {
        const PlumeView view(*scene_);
        const PlumeTerrain terrain{*plume_grid_, *plume_cover_, *scene_};
        const auto ground = terrain.ground();
        if (mist_.vertices.size() < 4 * plume_->mist().size())
            size_dust_vertices(mist_.vertices, plume_->mist().size());
        auto* quad = mist_.vertices.data();
        unsigned count = 0;
        for (const auto& puff : plume_->mist()) {
            const auto pose = plume_->sample(puff, ground);
            if (!pose || !view.visible(pose->center, pose->radius) || pose->opacity < 1.f / 255.f) continue;
            const auto right = view.world_from_eye[0] * pose->radius, up = view.world_from_eye[1] * pose->radius;
            const auto sight = pose->center - view.lighting.cameraPosition;
            const float distance = glm::length(sight);
            const float toward = distance > 0 ? glm::dot(sight, view.sun) / distance : 0.f;
            const auto color = particle_color(view.dust_light(pose->center, toward), pose->opacity);
            quad[0].position = pose->center - right - up;
            quad[1].position = pose->center + right - up;
            quad[2].position = pose->center + right + up;
            quad[3].position = pose->center - right + up;
            for (unsigned corner = 0; corner < 4; ++corner) quad[corner].color = color;
            quad += 4;
            ++count;
        }
        mist_.submit(renderer, count * 4, count * 6);
        stats.powder_mist += count;
    }

    pieces_.draw_grains();
}

void BoardEffects::count_drawn(BoardEffectStats& stats) const {
    if (!plume_ || !next_sample_) return;
    const auto drawn = pieces_.drawn();
    stats.powder_clumps = drawn.clumps;
    stats.powder_mist += drawn.grains;
    stats.powder_triangles =
        drawn.clumps * unsigned(clump_geometry().indices.size() / 3) + drawn.grains * unsigned(dust_corners.size() / 3);
    stats.particles = stats.powder_clumps + stats.powder_mist;
}

void BoardEffects::load(const CourseSource& source, const CourseScene& scene, bool original_tracks, bool powder,
                        float wind, glm::vec2 board_half_extent, PoseSampler* recorded_sampler,
                        PowderPlume::Detail detail, RecordedBody* recorded_body) {
    board_half_extent_ = board_half_extent;
    recorded_sampler_ = recorded_sampler;
    recorded_body_ = recorded_body;
    scene_ = &scene;
    if (original_tracks) marks_.emplace(source, board_half_extent);
    if (!powder) return;
    if (scene.wobble_snow) {
        load_plume(source, wind, detail);
        return; // The original dust ribbon would cover the translucent volume.
    }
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
    repeat_faces(indices_, unsigned(limit), 4, dust_corners);
    size_dust_vertices(vertices_, unsigned(limit));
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
    if (plume_) plume_->reset();
    plume_body_.reset();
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
    if (plume_) plume_->break_contact();
    plume_body_.reset();
}

void BoardEffects::step(const LiveRide& ride, const SnowCover& cover, bool emitting, const DeckSnowContact* support,
                        const RiderBodyTick* rider, std::span<const BodyImprint> imprints) {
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
    if (!action && !plume_) return;
    const auto p = ride.frame().position;
    const TrackPoint body{p.x, p.y, p.z};
    const auto velocity = ride.published_velocity();
    // Live motion already places this board at the completed tick's body.
    if (plume_) step_plume(ride.terrain(), cover, ride.physics_board(), body, velocity, ride.frame().airborne, rider,
                           imprints, support);
    if (action) refresh(action, ride.terrain(), cover, ride.physics_board(), body, velocity);
}

void BoardEffects::step_remote(const HeightField& grid, const SnowCover& cover, const RemoteRider& remote,
                               bool leaving, const RiderBodyTick* rider, std::span<const BodyImprint> imprints) {
    const auto action = advance(remote.airborne(), remote.effects_before());
    if (action || plume_) {
        // G 10082e6f: the mover reads the last board publication, but the
        // current predicted body and +118 sample estimate, not impact velocity.
        const auto& p = remote.body().position;
        const TrackPoint body{p.x, p.y, p.z};
        const auto velocity = remote.estimated_velocity();
        if (plume_)
            step_plume(grid, cover, remote.presented_board(), body, velocity, remote.airborne(), rider, imprints);
        if (action) refresh(action, grid, cover, remote.board_before(), body, velocity);
    }
    if (marks_ && leaving) marks_->close();
}

void BoardEffects::step_review(const HeightField& grid, const SnowCover& cover, const PoseSampler& rig,
                               const ReviewFrame& frame, bool emitting, bool reversing, float dispatch_time,
                               RecordedBody* rider) {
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
    if (plume_) {
        const auto tick = std::min(std::size_t(replay_display_tick(frame.cursor)), frame.path.points.size() - 1);
        seek_plume(grid, cover, rig, frame.path, tick, rider);
        next_sample_ = tick + 1;
    }
}

void BoardEffects::seek(const HeightField& grid, const SnowCover& cover, const Trajectory& recording, std::size_t sample) {
    if (!recorded_sampler_) return;
    if (next_sample_ > sample + 1) reset();
    const auto count = recording.points.size();
    if (plume_) seek_plume(grid, cover, *recorded_sampler_, recording, sample, recorded_body_);
    if (!trail_ && !marks_) {
        // The plume and its presentation use the same 100 Hz cursor.
        if (plume_) next_sample_ = std::min(sample, count - 1) + 1;
        return;
    }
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

unsigned BoardEffects::draw_board_trail(render::IRenderer& renderer) {
    return marks_ ? marks_->draw(renderer, *scene_) : 0;
}

BoardEffectStats BoardEffects::draw(render::IRenderer& renderer, unsigned trail_segments) {
    BoardEffectStats result;
    result.trail_segments = trail_segments;
    if (pool_) result.particles = draw_dust(renderer);
    if (trail_ && trail_->stream()) draw_stream(renderer, *trail_->stream(), result);
    if (plume_) {
        draw_plume(renderer, result);
        result.particles = result.powder_clumps + result.powder_mist;
    }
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
