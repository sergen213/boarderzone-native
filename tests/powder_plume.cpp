#include "ground_draw.hpp"
#include "ground_visibility.hpp"
#include "offscreen_renderer.hpp"
#include "ride_surface.hpp"
#include "snow.hpp"
#include "snow_interaction.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <iostream>
#include <numbers>
#include <optional>
#include <ranges>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

namespace {
namespace render = hr::render;
using namespace boarder;
using glm::vec3;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

bool same_launch(const PowderPlume::Launch& a, const PowderPlume::Launch& b) {
    return a.tick == b.tick && a.position == b.position && a.velocity == b.velocity && a.luck == b.luck;
}

auto find_launch(std::span<const PowderPlume::Launch> pieces, const PowderPlume::Launch& launch) {
    return std::ranges::find_if(pieces, [&](const auto& piece) { return same_launch(piece, launch); });
}

struct Snow {
    float slope = 0;
    bool snowy = true;
    float snow_end = 100;
    float across = 0; // world Z of the board

    PowderGround ground() const {
        return {this,
                [](const void* p, glm::vec2 at) { return static_cast<const Snow*>(p)->slope * at.x; },
                [](const void* p, glm::vec2 at) {
                    const auto& snow = *static_cast<const Snow*>(p);
                    return snow.snowy && at.x <= snow.snow_end ? .165f : 0.f;
                }};
    }

    PowderContact board(float x, vec3 velocity = {}) const {
        const vec3 p(x, slope * x, across);
        return {.center = p, .edge = p, .velocity = velocity,
                .up = glm::normalize(vec3(slope, -1, 0)), .radius = .3f};
    }
};

// The course as the plume kernels see it. The simulation above runs on the
// same height field, so its launches and the kernels' surface agree.
struct Stage {
    render::IRenderer& renderer;
    CourseScene scene;
    HeightField grid;
    SnowCover cover;

    template<class Height>
    Stage(render::IRenderer& target, unsigned columns, unsigned rows, float spacing, Height height)
        : renderer(target), grid{columns, rows, spacing, std::vector<float>(columns * rows)} {
        // The cubic spline reproduces a plane from samples one spacing ahead.
        for (unsigned z = 0; z < rows; ++z)
            for (unsigned x = 0; x < columns; ++x)
                grid.heights[z * columns + x] = height(glm::vec2(x + 1, z + 1) * spacing);
        scene.ground_surface.palette[0].powder = .165f;
        scene.volumetric_shadows = false;
        // An extreme sky keeps the faintest grain above zero, so only flight,
        // life, the surface and the view decide what is drawn.
        scene.lighting.ambient = vec3(1e6f);
        scene.lighting.sun.direction = glm::normalize(vec3(-.6f, .8f, 0));
    }

    void look(vec3 eye, vec3 target) {
        auto& lighting = scene.lighting;
        lighting.cameraPosition = eye;
        lighting.view = glm::lookAt(eye, target, vec3(0, -1, 0));
        lighting.projection = glm::perspective(glm::radians(90.f), 16.f / 9, .1f, 500.f);
        scene.projection_pixels = 1080 * lighting.projection[1][1];
    }

    PowderGround ground() const {
        return {&grid,
                [](const void* grid, glm::vec2 at) {
                    return float(ride_surface_height(*static_cast<const HeightField*>(grid), at.x, at.y));
                },
                [](const void*, glm::vec2) { return .165f; }};
    }
};

Stage slope_stage(render::IRenderer& renderer, float slope) {
    return {renderer, 128, 64, 1, [slope](glm::vec2 at) { return slope * at.x; }};
}

// One picture of a plume: a vertex per grain of the visible ranges and a shape
// per clump of the ring. A zero colour means nothing is drawn.
struct Picture {
    std::vector<PowderPlume::Launch> launches;
    std::vector<render::Vertex> grains, clumps;

    static bool drawn(const render::Vertex& vertex) { return vertex.color != 0; }

    struct Clump {
        vec3 centre;
        float radius;
        std::span<const render::Vertex> shape;
    };
    std::optional<Clump> clump(std::size_t index) const {
        const auto corners = detail::PlumePieces::clump_shape().size();
        const std::span shape(clumps.data() + index * corners, corners);
        if (!drawn(shape.front())) return {};
        vec3 centre(0);
        for (const auto& corner : shape) centre += corner.position / float(corners);
        float radius = 0;
        for (const auto& corner : shape) radius = std::max(radius, glm::distance(centre, corner.position));
        return Clump{centre, radius, shape};
    }
};

// The drawn buffers hold the visible launches only; back in launch order, with
// an invisible one all zero.
Picture picture(Stage& stage, detail::PlumePieces& pieces, const PowderPlume& plume,
                const RiderBodyTick* body = nullptr) {
    const auto sent = pieces.prepare(plume, stage.scene, stage.grid, stage.cover, plume.now(), body);
    Picture result;
    for (const auto range : plume.visible_grain_ranges())
        result.launches.insert(result.launches.end(), range.begin(), range.end());
    require(!sent.grains || result.launches.size() == sent.grains, "the kernels were not given every live grain");
    result.launches.resize(sent.grains);
    const std::size_t corners = detail::PlumePieces::clump_shape().size();
    const render::Vertex nothing{.normal = {}, .color = 0};
    result.grains.assign(sent.grains, nothing);
    result.clumps.assign(sent.clumps * corners, nothing);
    const auto drawn = pieces.drawn();
    auto& compute = *stage.renderer.compute();
    const auto read = [&](render::BufferHandle from, auto& into) {
        require(into.empty() || compute.readBuffer(from, 0, std::as_writable_bytes(std::span(into))),
                "cannot read the snow buffers");
    };

    std::vector<render::Vertex> records(sent.grains), written(drawn.grains);
    read(pieces.grain_records(), records);
    read(pieces.grain_vertices(), written);
    std::size_t next = 0;
    for (std::size_t i = 0; i < records.size(); ++i) {
        if (!records[i].color) continue;
        require(next < written.size() && !std::memcmp(&written[next], &records[i], sizeof(render::Vertex)),
                "the visible grains were not written in launch order");
        result.grains[i] = written[next++];
    }
    require(next == written.size(), "the draw command counts more grains than are visible");

    struct Pose { float centre[3], radius, spin, flying; std::uint32_t visible, pad; };
    std::vector<Pose> posed(sent.clumps);
    std::vector<render::Vertex> shapes(drawn.clumps * corners);
    read(pieces.clump_records(), posed);
    read(pieces.clump_vertices(), shapes);
    next = 0;
    for (std::size_t i = 0; i < posed.size(); ++i) {
        if (!posed[i].visible) continue;
        require(next < drawn.clumps, "a visible clump was not counted");
        const auto* from = &shapes[next++ * corners];
        vec3 centre(0);
        for (std::size_t corner = 0; corner < corners; ++corner) centre += from[corner].position / float(corners);
        require(glm::distance(centre, glm::make_vec3(posed[i].centre)) <= posed[i].radius + 1e-4f,
                "the visible clumps were not written in launch order");
        std::copy_n(from, corners, &result.clumps[i * corners]);
    }
    require(next == drawn.clumps, "the draw command counts more clumps than are visible");
    return result;
}

Picture picture(Stage& stage, const PowderPlume& plume) {
    detail::PlumePieces pieces;
    pieces.create(stage.renderer, plume, stage.scene, stage.grid, stage.cover);
    return picture(stage, pieces, plume);
}

bool same_picture(const Picture& a, const Picture& b) {
    const auto same = [](const std::vector<render::Vertex>& x, const std::vector<render::Vertex>& y) {
        return x.size() == y.size() && (x.empty() || !std::memcmp(x.data(), y.data(), x.size() * sizeof(x[0])));
    };
    return same(a.grains, b.grains) && same(a.clumps, b.clumps);
}

// What the CPU computed before the kernels did, over flat snow at height 0
// without baked shadows: the flight, exposure and lighting of Wobble FX (MIT),
// snow/docs/powder/grains.mjs at 23a6b012003b0ae1994ba65cafcb7a7c25182bf7.
namespace reference {
std::uint32_t scramble(std::uint32_t x) {
    x = (x ^ (x >> 16)) * 0x7feb352du;
    x = (x ^ (x >> 15)) * 0x846ca68bu;
    return x ^ (x >> 16);
}

float wave(glm::vec2 p) {
    const glm::ivec2 lattice(glm::floor(p));
    const auto base = glm::uvec2(lattice);
    const auto f = p - glm::vec2(lattice);
    const auto fade = f * f * f * (f * (f * 6.f - 15.f) + 10.f);
    constexpr std::uint32_t salt = 0x9e3779b9u;
    float corner[4];
    for (unsigned i = 0; i < 4; ++i) {
        const auto seed = scramble(base.x + (i & 1) + scramble(base.y + (i >> 1) + salt));
        const float angle = (scramble(seed + salt) >> 22) * (2 * std::numbers::pi_v<float> / 1024);
        corner[i] = glm::dot(glm::vec2(std::cos(angle), std::sin(angle)), f - glm::vec2(i & 1, i >> 1));
    }
    return 1.5f * glm::mix(glm::mix(corner[0], corner[1], fade.x), glm::mix(corner[2], corner[3], fade.x), fade.y);
}

vec3 swirl(vec3 p, float age) {
    return {wave(glm::vec2(p.z, -p.y) * .9f + glm::vec2(age * .23f, 7)),
            -.6f * wave(glm::vec2(p.x, p.z) * .8f + glm::vec2(age * .19f, 31)),
            wave(glm::vec2(p.x, -p.y) * .9f + glm::vec2(age * .21f, 57))};
}

struct Grain {
    vec3 position, right, up;
    std::uint32_t colour;
    // What the case exercised.
    float exposed = 1, sparkle = 1, open = 1;
};

std::optional<Grain> grain(const CourseScene& scene, const PowderPlume::Launch& launch, vec3 wind, std::size_t now) {
    const float elapsed = float(now - launch.tick) * .01f, luck = launch.luck;
    const float life = 1.1f + 3.4f * luck * luck;
    if (elapsed <= 0 || elapsed >= life) return {};
    const float heavy = .20f + .42f * std::pow(glm::fract(luck * 7.31f), 2.f);
    const float fall = .30f + 1.7f * heavy, sail = .95f - 1.1f * heavy;
    const float slowed = -heavy * std::expm1(-elapsed / heavy), drift = elapsed - slowed;
    auto centre = launch.position + launch.velocity * slowed + wind * (sail * drift);
    centre.y += fall * drift;
    if (elapsed > .05f) {
        const float loose = glm::smoothstep(.05f, 1.4f, elapsed);
        centre += loose * (.24f * swirl(launch.position * 1.3f + launch.velocity * .35f +
                                        vec3(luck * 2, -luck * 2, luck * 2), elapsed) +
                           .05f * swirl(launch.position * 5.f + launch.velocity * 1.6f +
                                        vec3(luck * 9, -luck * 9, luck * 9), elapsed * 2));
    }
    const float above = -centre.y;
    if (above < 0) return {};
    const float radius = .0009f + .0022f * std::pow(glm::fract(luck * 91.7f), 5.f);
    const float alpha = .35f * (1 - glm::smoothstep(life * .55f, life, elapsed)) * glm::smoothstep(0.f, .02f, above) *
                        (.16f + 1.9f * std::pow(glm::fract(luck * 57.31f), 4.f));
    if (alpha <= 0) return {};

    constexpr float shutter = 1.f / 90.f;
    const float duration = std::min(elapsed, shutter);
    const float previous_slowed = elapsed > shutter ? -heavy * std::expm1((shutter - elapsed) / heavy) : 0.f;
    const float travel = slowed - previous_slowed;
    const vec3 flow = wind * sail + vec3(0, fall, 0);
    const vec3 streak = launch.velocity * travel + flow * (duration - travel);
    Grain result{};
    if (glm::fract(luck * 13.7f) >= .72f) {
        const float clock = float(now) * .01f;
        result.sparkle += 9 * std::pow(std::abs(std::sin(clock * (4 + 9 * luck) + luck * 60)), 24.f);
    }

    const auto& lighting = scene.lighting;
    const glm::mat3 eye_from_world(lighting.view), world_from_eye = glm::transpose(eye_from_world);
    const float focal = scene.projection_pixels * .5f;
    const float near_plane = lighting.projection[3][2] / (lighting.projection[2][2] - 1.f);
    const float far_plane = -lighting.projection[3][2] / (-lighting.projection[2][2] - 1.f);
    const glm::vec2 screen_half(focal / lighting.projection[0][0], focal / lighting.projection[1][1]);
    const vec3 offset = centre - lighting.cameraPosition, eye = eye_from_world * offset;
    const float depth = -eye.z;
    if (depth < near_plane || depth > far_plane) return {};
    const glm::vec2 now_on_screen = glm::vec2(eye) * (focal / depth);
    const vec3 exposure = eye_from_world * streak;
    result.exposed = exposure.z < 0 ? std::min(1.f, (depth - near_plane) / -exposure.z) : 1.f;
    const vec3 previous = eye - result.exposed * exposure;
    const glm::vec2 along = now_on_screen - glm::vec2(previous) * (focal / -previous.z);
    const float smear = glm::length(along);
    const glm::vec2 ahead = smear > .01f ? along / smear : glm::vec2(1, 0);
    const float far = glm::length(offset);
    const float blur = std::min(90.f, std::abs(.25f - 1.f / far) * .008f * focal);
    const float real = radius * focal / far;
    const float disc = std::max(real, 2.3f * screen_half.y / 1350.f) + blur;
    const float width = .6f * disc;
    const auto right_pixels = ahead * (width + .5f * smear), up_pixels = glm::vec2(-ahead.y, ahead.x) * width;
    const auto half_exposure = along * .5f;
    if (glm::any(glm::greaterThan(glm::abs(now_on_screen - half_exposure),
                                  screen_half + glm::abs(right_pixels) + glm::abs(up_pixels) + 1.f))) return {};
    const float coverage = std::min(1.f, real * real / (disc * disc)) * disc / (disc + smear);

    const vec3 sun = -lighting.sun.direction;
    if (elapsed < 1.1f) {
        const auto heading = glm::normalize(glm::vec2(launch.velocity.x, launch.velocity.z) + 1e-4f);
        const auto sun_heading = glm::normalize(glm::vec2(sun.x, sun.z) + 1e-4f);
        const float side = glm::mix(.34f, 1.f, glm::smoothstep(-.7f, .6f, glm::dot(heading, sun_heading)));
        result.open = glm::mix(side, 1.f, glm::smoothstep(.1f, 1.1f, elapsed));
    }
    constexpr float forward = .66f;
    const float g = 1 + forward * forward - 2 * forward * glm::dot(offset / far, sun);
    const float phase = std::min(1.1f, (1 - forward * forward) / (g * std::sqrt(g)) * .105f + .07f);
    const vec3 warmth = .62f * vec3(.92f, .95f, 1.05f) + .38f * vec3(1.04f, .87f, .64f);
    vec3 direct = lighting.ambient * 1.05f + lighting.sun.color * warmth * phase;
    for (const auto& lamp : lighting.points) {
        const float reach = glm::max(0.f, 1.f - glm::distance(lamp.position, centre) / lamp.range);
        direct += lamp.color * reach * reach;
    }
    const vec3 scatter = glm::mix(lighting.ambient * 1.15f, direct, result.open);
    const float opacity = alpha * std::min(1.f, coverage * 2.6f);
    const float energy = (1.15f / .35f) * opacity * result.sparkle;
    const auto rgb = glm::uvec3(glm::clamp(scatter * vec3(.95f, .97f, 1.f) * energy, 0.f, 1.f) * 255.f + .5f);
    result.colour = (std::uint32_t(opacity * 255.f + .5f) << 24) | rgb.r | (rgb.g << 8) | (rgb.b << 16);
    if (!result.colour) return {};
    const auto to_world = [&](glm::vec2 p) { return world_from_eye * vec3(p * (depth / focal), 0); };
    result.position = centre - to_world(half_exposure);
    result.right = to_world(right_pixels);
    result.up = to_world(up_pixels);
    return result;
}

vec3 clump_at(const PowderPlume::Launch& launch, float flight) {
    auto p = launch.position + .94f * flight * launch.velocity;
    p.y += .5f * 8.6f * flight * flight;
    return p;
}

struct Clump {
    std::vector<render::Vertex> corners;
    bool settled = false;
};

std::optional<Clump> clump(const CourseScene& scene, const PowderPlume::Launch& launch, std::size_t now) {
    const float elapsed = float(now - launch.tick) * .01f, luck = launch.luck;
    if (elapsed <= 0 || elapsed > 240.f) return {};
    const double refill = scene.snow_refill / 100.;
    const float buried = float(now * refill - std::floor(1000. * (launch.tick * refill)) / 1000.);
    float radius = .0018f + .020f * std::pow(glm::fract(luck * 17.3f), 6.f);
    if (launch.velocity.y > 0) radius *= 1.9f;
    if (buried > 2 * radius) return {};

    float time = -1, low = 0;
    for (int i = 1; i <= 18; ++i) {
        float high = i * .085f;
        if (clump_at(launch, high).y > 0) {
            for (int j = 0; j < 5; ++j) {
                const float middle = (low + high) * .5f;
                if (clump_at(launch, middle).y > 0) high = middle;
                else low = middle;
            }
            time = high;
            break;
        }
        if (high >= elapsed) break;
        low = high;
    }
    const bool settled = time > 0 && elapsed >= time;
    if (time < 0 && elapsed > 1.5f) return {};
    const float fly = settled ? time : elapsed;
    auto centre = clump_at(launch, fly);
    const auto& lighting = scene.lighting;
    radius *= glm::smoothstep(.2f, 2.f, glm::distance(lighting.cameraPosition, centre));
    if (buried > 2 * radius) return {};
    if (settled) centre.y = .15f * radius + buried;

    const float spin = fly * (6 + 16 * glm::fract(luck * 3.1f)) + luck * 40;
    const float flying = settled ? 1.f - glm::smoothstep(0.f, .1f, elapsed - time) : 1.f;
    const float c = std::cos(spin), si = -std::sin(spin);
    const vec3 axis = glm::normalize(glm::fract(vec3(5.3f, 9.7f, 2.9f) * luck) - .49f) * vec3(1, -1, 1);
    const auto rotate = [&](vec3 p) { return c * p + si * glm::cross(axis, p) + (1 - c) * glm::dot(axis, p) * axis; };

    const vec3 sun = -lighting.sun.direction;
    const float toward = std::max(0.f, glm::dot(glm::normalize(centre - lighting.cameraPosition), sun));
    const float toward2 = toward * toward, thickness = .003f + .9f * radius;
    const vec3 sunlight = lighting.sun.color;
    const float backlight = .90f + .90f * toward2 * toward2;
    const vec3 transmission = (1.f / (thickness + .0028f)) * .0014f * (.10f + .90f * toward2 * toward) *
                              glm::exp(-thickness * vec3(9, 4, 0));
    const vec3 fill = sunlight * glm::mix(.17f, .18f, flying) + lighting.ambient * (.55f * flying);
    Clump result{.corners = {}, .settled = settled};
    for (const auto& corner : detail::PlumePieces::clump_shape()) {
        render::Vertex vertex{};
        vertex.position = centre + radius * rotate(corner.position);
        vertex.normal = rotate(corner.normal);
        const float facing = glm::dot(vertex.normal, sun);
        const float lands = std::max(0.f, (facing + .02f) / 1.02f);
        const vec3 through = transmission * (1.f - glm::smoothstep(-.35f, .35f, facing));
        const vec3 direct = (lands + through) * backlight * sunlight;
        const float open = glm::mix(std::clamp(.5f - .42f * vertex.normal.y, .25f, 1.f), 1.f, flying);
        const vec3 bounce = sunlight * (std::max(0.f, -sun.y) * .07f * (.5f + .5f * vertex.normal.y));
        const vec3 ambient = (lighting.ambient + bounce) * open / (1.f - vec3(.69f, .81f, .91f) * (1.f - open));
        const vec3 lit = (direct + ambient) * vec3(.91f, .94f, .97f) * ((.52f + .84f * .55f) * 1.3f) + fill;
        const auto rgb = glm::uvec3(glm::clamp(lit, 0.f, 1.f) * 255.f);
        vertex.color = 0xff000000u | rgb.r | (rgb.g << 8) | (rgb.b << 16);
        result.corners.push_back(vertex);
    }
    return result;
}
} // namespace reference

int channel_difference(std::uint32_t a, std::uint32_t b) {
    int worst = 0;
    for (int shift = 0; shift < 32; shift += 8)
        worst = std::max(worst, std::abs(int((a >> shift) & 255) - int((b >> shift) & 255)));
    return worst;
}

void compare_with_reference(const Stage& stage, const PowderPlume& plume, const Picture& shot) {
    for (std::size_t i = 0; i < shot.grains.size(); ++i) {
        const auto& gpu = shot.grains[i];
        const auto cpu = reference::grain(stage.scene, shot.launches[i], plume.wind(), plume.now());
        // A grain on the edge of invisibility may round either way.
        if (bool(cpu) != Picture::drawn(gpu)) {
            require(channel_difference(cpu ? cpu->colour : gpu.color, 0) <= 1, "the kernel drew a different set of grains");
            continue;
        }
        if (!cpu) continue;
        require(glm::distance(cpu->position, gpu.position) < 1e-4f && glm::distance(cpu->right, gpu.normal) < 1e-4f &&
                glm::distance(cpu->up, vec3(gpu.uv0, gpu.uv1.x)) < 1e-4f, "a grain quad moved");
        require(channel_difference(cpu->colour, gpu.color) <= 1, "a grain changed colour");
    }
    const auto corners = detail::PlumePieces::clump_shape().size();
    require(shot.clumps.size() == plume.clumps().size() * corners, "a clump slot was left out");
    for (std::size_t i = 0; i < plume.clumps().size(); ++i) {
        const auto cpu = reference::clump(stage.scene, plume.clumps()[i], plume.now());
        const std::span gpu(shot.clumps.data() + i * corners, corners);
        require(bool(cpu) == Picture::drawn(gpu.front()), "the kernel drew a different set of clumps");
        for (std::size_t corner = 0; cpu && corner < corners; ++corner) {
            const auto& a = cpu->corners[corner];
            require(glm::distance(a.position, gpu[corner].position) < 1e-4f &&
                    glm::distance(a.normal, gpu[corner].normal) < 1e-4f, "a clump corner moved");
            require(channel_difference(a.color, gpu[corner].color) <= 1, "a clump changed colour");
        }
    }
}

// Fixed launches against the formulas the kernels replaced, then the same
// mirror across a wrapped ring and a reset.
void kernels_match_the_formulas_they_replaced(render::IRenderer& renderer) {
    auto stage = slope_stage(renderer, 0);
    stage.look({20, -1, 22}, {20, -.5f, 20});
    stage.scene.lighting.ambient = vec3(.35f, .38f, .45f);
    stage.scene.lighting.sun.color = vec3(1.f, .9f, .8f);
    stage.scene.lighting.points = {{.position = {19, -1, 21}, .color = {.6f, .4f, .2f}, .range = 4}};
    const auto ground = stage.ground();
    PowderPlume powder(1, {.6f, -.8f, 0}, PowderPlume::Detail::background);
    const auto pass = [&](unsigned ticks) {
        for (unsigned i = 0; i < ticks; ++i) powder.step(ground, {.airborne = true});
    };
    // Late enough for the sparkle's phase to be far beyond one turn.
    constexpr std::size_t now = 100000;
    pass(now + 1);

    struct Case {
        const char* name;
        unsigned age;
        vec3 position, velocity;
        float luck;
        bool drawn;
    };
    // Oldest first: the ring is in launch order.
    constexpr Case cases[]{
        {"outlived", 200, {20, -.8f, 21}, {0, -3, 0}, .05f, false},
        {"old", 200, {20, -.8f, 21}, {0, -3, 0}, .76281f, true},
        {"tumbling", 50, {20.2f, -1.2f, 20.5f}, {.5f, -4, .2f}, .431f, true},
        {"sunny side", 20, {20, -1, 21}, {4, -2, 0}, .327f, true},
        {"shaded side", 20, {20, -1, 21}, {-4, -2, 0}, .327f, true},
        {"below the snow", 10, {20, -.05f, 21}, {0, 3, 0}, .5f, false},
        {"sparkling", 7, {20.1f, -.9f, 21.2f}, {.5f, -1, 0}, .2071f, true},
        {"sparkling later", 6, {19.9f, -.9f, 21.2f}, {-.5f, -1, 0}, .2834f, true},
        {"sparkling too", 6, {19.8f, -.9f, 21.1f}, {0, -1, .5f}, .3583f, true},
        {"long streak", 5, {19.6f, -.7f, 20.8f}, {9, -2, 1}, .642f, true},
        {"behind the eye", 3, {20, -1, 22.5f}, {0, 0, 0}, .5f, false},
        {"skimming", 1, {20, -.01f, 21}, {2, 0, 0}, .642f, true},
        {"near plane", 1, {20, -.98f, 21.93f}, {0, 0, -8}, .642f, true},
        {"fresh", 1, {20, -.6f, 21}, {1, -3, 0}, .76281f, true},
        {"not yet exposed", 0, {20, -.8f, 21}, {1, -3, 0}, .5f, false},
    };
    for (const auto& piece : cases) {
        const PowderPlume::Launch launch{piece.position, piece.velocity, std::uint32_t(now - piece.age), piece.luck};
        powder.throw_grain(launch);
        const auto expected = reference::grain(stage.scene, launch, powder.wind(), powder.now());
        if (bool(expected) != piece.drawn) throw std::runtime_error(std::string("unexpected case: ") + piece.name);
    }
    const auto find = [&](std::string_view name) {
        const auto piece = std::ranges::find_if(cases, [&](const Case& c) { return name == c.name; });
        return *reference::grain(stage.scene, {piece->position, piece->velocity, std::uint32_t(now - piece->age),
                                               piece->luck}, powder.wind(), powder.now());
    };
    require(find("near plane").exposed < .9f, "no case's exposure reaches behind the near plane");
    require(find("shaded side").open < find("sunny side").open, "no case is on the shaded side");
    require(std::max({find("sparkling").sparkle, find("sparkling later").sparkle, find("sparkling too").sparkle}) > 2,
            "no case catches the light");

    // Flying, rising, settled on the snow, expired and under new snow.
    for (const auto& [age, velocity, luck] : {std::tuple{24001u, vec3(1, -2, 0), .3f},
                                              std::tuple{300u, vec3(.4f, -3, .2f), .61f},
                                              std::tuple{120u, vec3(-.5f, -4, 0), .17f},
                                              std::tuple{20u, vec3(1, -4, .3f), .83f},
                                              std::tuple{4u, vec3(0, 1, -1), .47f}})
        powder.throw_clump({{20, -.7f, 21}, velocity, std::uint32_t(now - age), luck});

    detail::PlumePieces pieces;
    pieces.create(renderer, powder, stage.scene, stage.grid, stage.cover);
    const auto compare = [&] { compare_with_reference(stage, powder, picture(stage, pieces, powder)); };
    compare();
    stage.scene.snow_refill = .0004f;
    compare();

    // Wrap both rings: the newest launches replace the oldest slots.
    pass(400);
    const auto throw_many = [&](unsigned grains, unsigned clumps, unsigned span) {
        for (unsigned i = 0; i < grains; ++i) {
            const auto& piece = cases[i % std::size(cases)];
            powder.throw_grain({piece.position + vec3(.001f * (i % 97), 0, -.001f * (i % 89)), piece.velocity,
                                std::uint32_t(powder.now() - span + 1 + i * span / grains),
                                glm::fract(piece.luck + .618034f * i)});
        }
        for (unsigned i = 0; i < clumps; ++i)
            powder.throw_clump({{20 + .001f * (i % 97), -.7f, 21}, {.01f * (i % 41) - .2f, -3, .1f},
                                std::uint32_t(powder.now() - i % span), glm::fract(.618034f * i)});
    };
    throw_many(powder.grain_capacity() - 5, powder.clump_capacity() - 2, 300);
    require(powder.grains().size() == powder.grain_capacity() && powder.clumps().size() == powder.clump_capacity(),
            "the rings did not fill");
    compare();

    powder.reset();
    pass(1000);
    throw_many(40, 7, 30);
    compare();
}

void compare_plume_history(const PowderPlume& a, const PowderPlume& b) {
    const auto same_puff = [](const auto& x, const auto& y) {
        return same_launch(x.launch, y.launch) && x.radius == y.radius && x.opacity == y.opacity && x.out == y.out;
    };
    require(std::ranges::equal(a.grains(), b.grains(), same_launch) &&
            std::ranges::equal(a.mist(), b.mist(), same_puff),
            "rebuilding the wake changed its spray, mist, or retained launch order");
    require(std::ranges::equal(a.clumps(), b.clumps(), same_launch),
            "rebuilding the wake changed the settled fragments or their ring order");
}

// A part lying across X with its stretch centred on `at`, coming down at
// `impact` and sliding on at `speed`.
BodyImprint lying_part(BodyPart part, vec3 at, float half_width, float impact, float speed, float depth = .1f) {
    const vec3 half(0, 0, .25f);
    return {.part = part, .from_a = at - half, .from_b = at + half, .to_a = at - half, .to_b = at + half,
            .velocity = {speed, impact, 0}, .up = {0, -1, 0}, .half_width = half_width, .depth = depth,
            .impact = impact};
}

constexpr PowderContact clear_board{.airborne = true};

void a_falling_body_throws_snow_where_it_lands() {
    const Snow snow{};
    const auto ground = snow.ground();
    PowderPlume powder(0, {.6f, -.8f, 0});
    struct Dust {
        const RiderBodyTick* body = nullptr;
        std::size_t deposits = 0;
        static void observe(void* context, std::size_t tick, std::span<const PowderPlume::Deposit> deposits,
                            const RiderBodyTick* body) {
            if (tick == PowderPlume::flow_reset) return;
            auto& dust = *static_cast<Dust*>(context);
            dust.body = body;
            dust.deposits += deposits.size();
        }
    } dust;
    powder.set_flow_observer(&dust, Dust::observe);
    const RiderBodyTick body{};
    BodyImprints hit;
    hit.add(lying_part(BodyPart::torso, {20, 0, 20}, .15f, 4, 0));
    powder.step(ground, clear_board, &body, hit.all());
    require(dust.body == &body && dust.deposits > 10, "the splash raised no dust for the air grid");
    require(powder.grains().size() > 5000 && powder.clumps().size() > 100, "a hard fall threw little snow");
    float across = 0, along = 0;
    for (const auto& grain : powder.grains()) {
        across = std::max(across, std::abs(grain.position.x - 20));
        along = std::max(along, std::abs(grain.position.z - 20));
        require(grain.position.y <= .0001f && grain.position.y > -.04f, "a grain left from below the surface");
    }
    // The crown leaves the footprint of a .80 by .30 m torso, not a disc elsewhere.
    require(across < .25f && along < .5f && along > .3f && along > 1.5f * across,
            "the crown did not leave from the lying torso");

    // A hand brushing by draws a small spray and no splash.
    PowderPlume hand(0, {.6f, -.8f, 0});
    BodyImprints brush;
    brush.add(lying_part(BodyPart::right_forearm, {20, 0, 20}, .05f, 0, 4, .04f));
    for (unsigned i = 0; i < 100; ++i) hand.step(ground, clear_board, &body, brush.all());
    require(hand.grains().size() > 100 && hand.grains().size() < powder.grains().size() / 2,
            "a dragged hand did not draw a small spray");
    for (const auto& grain : hand.grains())
        require(std::abs(grain.position.x - 20) < .1f && std::abs(grain.position.z - 20) < .1f,
                "the spray of a dragged hand did not leave from it");
}

void the_body_leaves_the_board_spray_alone() {
    const Snow snow{};
    const auto ground = snow.ground();
    const auto board = [&](unsigned tick) {
        if (tick == 0) return PowderContact{.velocity = {4, 7, 0}, .airborne = true};
        return snow.board(20 + .04f * tick, {4, 0, 0});
    };
    PowderPlume alone(0, {.6f, -.8f, 0}), clear(0, {.6f, -.8f, 0}), struck(0, {.6f, -.8f, 0});
    const RiderBodyTick body{};
    BodyImprints hit;
    hit.add(lying_part(BodyPart::torso, {18, 0, 24}, .15f, 4, 3));
    for (unsigned tick = 0; tick < 80; ++tick) {
        alone.step(ground, board(tick));
        clear.step(ground, board(tick), &body, {});
        struck.step(ground, board(tick), &body, tick == 10 ? hit.all() : std::span<const BodyImprint>{});
    }
    compare_plume_history(alone, clear);
    require(struck.grains().size() > alone.grains().size() + 1000, "the body hit threw nothing");
    // Every board launch is still there, in order, between the body's.
    const auto holds = [](auto all, auto part) {
        std::size_t next = 0;
        for (const auto& launch : all)
            if (next < part.size() && same_launch(launch, part[next])) ++next;
        return next == part.size();
    };
    require(holds(struck.grains(), alone.grains()) && holds(struck.clumps(), alone.clumps()),
            "a body in the snow changed the board's spray");
    require(std::ranges::is_sorted(struck.grains(), std::ranges::less{}, &PowderPlume::Launch::tick),
            "body grains broke the launch order");
}

void seeking_replays_a_tumble() {
    const Snow snow{};
    const auto ground = snow.ground();
    const auto route = [&](std::size_t tick) {
        std::optional<RiderBodyTick> body(std::in_place);
        BodyImprints imprints;
        if (tick % 25 == 5) imprints.add(lying_part(BodyPart::torso, {20 + .02f * tick, 0, 20}, .15f, 3, 5));
        if (tick % 40 > 20) imprints.add(lying_part(BodyPart::left_shin, {20 + .02f * tick, 0, 20.5f}, .08f, 0, 5));
        return PowderInput(clear_board, body, imprints);
    };
    PowderPlume watched(0, {.6f, -.8f, 0}), sought(0, {.6f, -.8f, 0});
    watched.seek(ground, 90, route);
    for (std::size_t tick = 0; tick <= 200; ++tick) watched.seek(ground, tick, route);
    sought.seek(ground, 200, route);
    compare_plume_history(watched, sought);
}

void plough_respects_contact_and_surface() {
    const Snow snow{.15f, true, .10f};
    const auto ground = snow.ground();
    PowderPlume powder(0, {0, -1, 0});
    for (unsigned i = 0; i < 20; ++i) {
        auto board = snow.board(-.5f, {3, .45f, 0});
        board.airborne = true;
        powder.step(ground, board);
    }
    require(powder.clumps().empty() && powder.grains().empty(), "airborne rider ploughed snow");
    for (unsigned i = 0; i < 25; ++i)
        powder.step(ground, snow.board(-.5f + .03f * i, {3, .45f, 0}));
    require(!powder.clumps().empty() && !powder.grains().empty(), "grounded board failed to throw snow");
    for (const auto& clump : powder.clumps())
        require(clump.position.x <= snow.snow_end, "snow clump originated off the snow");
    const auto previous = powder.grains().size();
    const auto start = powder.clumps().size();
    for (unsigned i = 0; i < 20; ++i)
        powder.step(ground, snow.board(2 + .03f * i, {3, .45f, 0}));
    require(powder.grains().size() == previous && powder.clumps().size() == start,
            "board emitted new ejecta on a non-snow surface");
}

void only_a_hard_landing_on_snow_makes_a_crown() {
    const Snow snow{.23f};
    const auto ground = snow.ground();
    PowderPlume powder(0, {.6f, -.8f, 0});
    powder.step(ground, {.velocity = {0, .6f, 0}, .airborne = true});
    powder.step(ground, snow.board(0));
    require(powder.clumps().empty(), "gentle touchdown made an impact crown");
    const Snow bare{.23f, false};
    powder.step(bare.ground(), {.velocity = {0, 7, 0}, .airborne = true});
    powder.step(bare.ground(), bare.board(0));
    require(powder.clumps().empty(), "a touchdown on bare ground made a snow crown");
    powder.step(ground, {.velocity = {0, 7, 0}, .airborne = true});
    powder.break_contact();
    powder.step(ground, snow.board(0));
    require(powder.clumps().empty(), "a recovery turned the old falling velocity into a landing");
    powder.step(ground, {.velocity = {0, 7, 0}, .airborne = true});
    powder.step(ground, snow.board(0));
    for (unsigned i = 0; i < 15; ++i) powder.step(ground, snow.board(0));
    require(powder.clumps().size() > 100, "landing did not throw a substantial crown");
    const auto count = powder.clumps().size();
    for (unsigned i = 0; i < 180; ++i) powder.step(ground, snow.board(0));
    require(powder.clumps().size() == count, "stationary board threw more clumps after landing");
}

void crown_opens_settles_and_is_buried(render::IRenderer& renderer) {
    constexpr float slope = .23f;
    auto stage = slope_stage(renderer, slope);
    stage.look({20, 2.5f, 26}, {20, 4.5f, 20});
    const Snow snow{.slope = slope, .across = 20};
    const auto ground = stage.ground();
    PowderPlume powder(0, {.6f, -.8f, 0});
    powder.step(ground, {.velocity = {0, 7, 0}, .airborne = true});
    for (unsigned i = 0; i < 16; ++i) powder.step(ground, snow.board(20));
    detail::PlumePieces pieces;
    pieces.create(renderer, powder, stage.scene, stage.grid, stage.cover);
    const auto flying = picture(stage, pieces, powder);
    bool left = false, right = false, lifted = false;
    for (std::size_t i = 0; i < powder.clumps().size(); ++i) {
        const auto clump = flying.clump(i);
        if (!clump) continue;
        left |= clump->centre.x < 19.8f;
        right |= clump->centre.x > 20.2f;
        lifted |= slope * clump->centre.x - clump->centre.y > .1f;
    }
    require(left && right && lifted, "landing crown did not open outward and lift off the slope");

    for (unsigned i = 0; i < 150; ++i) powder.step(ground, snow.board(20));
    const auto landed = picture(stage, pieces, powder);
    std::size_t settled = 0;
    for (std::size_t i = 0; i < powder.clumps().size(); ++i) {
        const auto clump = landed.clump(i);
        if (!clump) continue;
        ++settled;
        require(std::abs(clump->centre.y - slope * clump->centre.x) < clump->radius + .001f,
                "clump settled above or inside the wrong slope height");
    }
    require(settled > 100, "the crown did not come to rest on the slope");
    for (unsigned i = 0; i < 35; ++i) powder.step(ground, snow.board(20));
    const auto resting = picture(stage, pieces, powder);
    require(std::ranges::equal(landed.clumps, resting.clumps,
                               [](const auto& a, const auto& b) { return a.position == b.position; }),
            "settled clumps continued moving");

    stage.scene.snow_refill = .0015f;
    const auto dusted = picture(stage, pieces, powder);
    std::size_t covered = 0;
    for (std::size_t i = 0; i < powder.clumps().size(); ++i) {
        const auto before = resting.clump(i), after = dusted.clump(i);
        if (!before || !after) continue;
        // The fresh snow since the launch, whose baseline is whole millimetres.
        const auto tick = powder.clumps()[i].tick;
        const float depth = float(powder.now()) * .000015f - std::floor(float(tick) * .015f) * .001f;
        require(std::abs(after->centre.y - before->centre.y - depth) < .0001f,
                "fresh snow did not cover the deposited clump from its quantized launch depth");
        ++covered;
    }
    require(covered > 100, "fresh snow hid clumps that still stand above it");
    stage.scene.snow_refill = .03f; // more than any clump's height since its launch
    const auto buried = picture(stage, pieces, powder);
    require(std::ranges::none_of(buried.clumps, Picture::drawn), "fully buried clumps were still visible");
}

void sliding_impact_sweeps_the_deck_without_changing_the_fall() {
    const Snow snow{.25f};
    const auto ground = snow.ground();
    auto still = snow.board(0);
    // Board is moving broadside on the slope: its long axis is across the sweep.
    constexpr float half_width = .13f, half_length = .72f;
    still.radius = std::sqrt(4 * half_width * half_length / std::numbers::pi_v<float>);
    auto moving = still;
    moving.deck_half_length = {0, 0, half_length};
    moving.velocity = {30, 30 * snow.slope, 0};
    auto falling = moving;
    falling.velocity = {.001f, 4, 0};

    struct Dust {
        PowderPlume::Deposit center{};
        float farthest_side = 0, farthest_back = 0;
        static void observe(void* context, std::size_t tick, std::span<const PowderPlume::Deposit> deposits,
                            const RiderBodyTick*) {
            if (tick != 1) return;
            auto& dust = *static_cast<Dust*>(context);
            for (const auto& deposit : deposits) {
                if (deposit.out > 1.f) dust.center = deposit;
                else {
                    dust.farthest_side = std::max(dust.farthest_side, std::abs(deposit.position.z));
                    dust.farthest_back = std::min(dust.farthest_back, deposit.position.x);
                }
            }
        }
    } still_dust, moving_dust, falling_dust;
    PowderPlume vertical(0, {.6f, -.8f, 0}), sliding(0, {.6f, -.8f, 0}), falling_on_slope(0, {.6f, -.8f, 0});
    const auto touch_down = [&](PowderPlume& powder, Dust& dust, const PowderContact& board, vec3 approach) {
        powder.set_flow_observer(&dust, Dust::observe);
        powder.step(ground, {.velocity = approach, .airborne = true});
        require(powder.clumps().empty() && powder.grains().empty() && powder.mist().empty(),
                "moving approach emitted snow before contact");
        powder.step(ground, board);
    };
    touch_down(vertical, still_dust, still, -4.f * still.up);
    touch_down(sliding, moving_dust, moving, moving.velocity - 4.f * moving.up);
    touch_down(falling_on_slope, falling_dust, falling, {0, -4.f / falling.up.y, 0});

    const auto check_ejecta = [&](auto vertical_pieces, auto sliding_pieces, auto falling_pieces) {
        require(!vertical_pieces.empty() && sliding_pieces.size() >= vertical_pieces.size() &&
                falling_pieces.size() >= vertical_pieces.size(), "slide or fall lost the impact ejecta");
        float front = 0, back = 0, side = 0;
        for (std::size_t i = 0; i < vertical_pieces.size(); ++i) {
            const auto& original = vertical_pieces[i];
            const auto& swept = sliding_pieces[i];
            require(glm::length(swept.velocity - original.velocity) < .00001f,
                    "riding speed changed the vertical impact's ejection angles or energy");
            require(glm::length(falling_pieces[i].position - original.position) < .00002f &&
                    std::abs(original.position.z) < .4f,
                    "near-vertical travel across an inclined surface stretched the donor crown");
            const auto p = swept.position;
            front = std::max(front, p.x);
            back = std::min(back, p.x);
            side = std::max(side, std::abs(p.z));
            const float lift = snow.slope * p.x - p.y;
            require(lift >= 0 && lift <= .03001f, "swept source was not reprojected onto the terrain");
        }
        require(front < .21f && back < -.33f && side > .53f,
                "sliding ejecta did not cover the broadside deck and one trailing contact step");
    };
    // At this impact neither grain nor clump pool wraps. Any new plough pieces
    // follow the crown, so the same donor samples can be compared directly.
    check_ejecta(vertical.grains(), sliding.grains(), falling_on_slope.grains());
    check_ejecta(vertical.clumps(), sliding.clumps(), falling_on_slope.clumps());
    require(moving_dust.farthest_side > .55f && moving_dust.farthest_back < -.25f,
            "rising dust carriers were still anchored to the circular impact");
    const auto& cloud = moving_dust.center;
    require(cloud.amount > 0 && std::abs(cloud.amount - still_dust.center.amount) < .00001f &&
            glm::length(falling_dust.center.position - still_dust.center.position) < .00002f,
            "sliding changed the dust impulse, or vertical fall moved its center");
    require(std::abs(cloud.position.x + .15f) < .00001f &&
            std::abs(cloud.position.y - (snow.slope * cloud.position.x - .02f)) < .00001f &&
            !sliding.mist().empty() && sliding.mist().front().launch.position == cloud.position,
            "center cloud drifted off the swept footprint or disagreed with the mist mesh");
}

void grains_start_at_launch_drift_with_the_wind_and_stay_above_the_surface(render::IRenderer& renderer) {
    auto stage = slope_stage(renderer, 0);
    stage.look({20, -1.5f, 25}, {20, -.5f, 20});
    const Snow snow{.across = 20};
    const auto ground = stage.ground();
    PowderPlume calm(0, {.6f, -.8f, 0}), windy(2, {.6f, -.8f, 0});
    const auto step = [&](const PowderContact& contact) {
        calm.step(ground, contact);
        windy.step(ground, contact);
    };
    step({.velocity = {0, 8, 0}, .airborne = true});
    step(snow.board(20));
    require(picture(stage, calm).grains.empty(), "grain appeared before it had an exposure");
    step({.airborne = true});
    const auto first = picture(stage, calm);
    const auto on_screen = [&](vec3 at) {
        const auto clip = stage.scene.lighting.projection * stage.scene.lighting.view * glm::vec4(at, 1);
        return glm::vec2(clip) / clip.w;
    };
    std::size_t exposed = 0;
    for (std::size_t i = 0; i < first.grains.size(); ++i) {
        const auto& grain = first.grains[i];
        if (!Picture::drawn(grain)) continue;
        // Half way across the exposure, which opens at the launch point.
        const auto& launch = first.launches[i];
        const auto middle = (on_screen(launch.position) + on_screen(launch.position + launch.velocity * .0098f)) * .5f;
        require(glm::distance(on_screen(grain.position), middle) < .001f, "first exposure went past the launch point");
        ++exposed;
    }
    require(exposed > 1000, "the first exposure drew no grains");

    for (unsigned i = 0; i < 100; ++i) step({.airborne = true});
    const auto still = picture(stage, calm), blown = picture(stage, windy);
    const auto middle = [](const Picture& shot) {
        vec3 sum(0);
        float count = 0;
        for (const auto& grain : shot.grains) {
            if (!Picture::drawn(grain)) continue;
            require(grain.position.y < .02f, "a grain stayed visible below the snow");
            sum += grain.position;
            ++count;
        }
        require(count > 1000, "the crown vanished within a second");
        return sum / count;
    };
    const auto calm_middle = middle(still), windy_middle = middle(blown);
    require(windy_middle.x > calm_middle.x + .3f && windy_middle.z > calm_middle.z + .1f,
            "fine particles did not advect with the wind");

    // Raise the ride surface: what flies below it is inside the snow.
    for (auto& height : stage.grid.heights) height = -.5f;
    detail::PlumePieces pieces;
    pieces.create(renderer, calm, stage.scene, stage.grid, stage.cover);
    const auto raised = picture(stage, pieces, calm);
    std::size_t above = 0, clipped = 0;
    for (std::size_t i = 0; i < raised.grains.size(); ++i) {
        const bool was = Picture::drawn(still.grains[i]), is = Picture::drawn(raised.grains[i]);
        if (is) {
            require(raised.grains[i].position.y < -.48f, "the raised snow did not clip a grain inside it");
            ++above;
        } else if (was) ++clipped;
    }
    require(above && clipped, "raising the surface did not split the spray");
}

// The pressed bed of the drawn snow: grains fall into it and clumps come to
// rest on its floor, as CourseScene::snow_rise places it.
void spray_follows_the_displaced_snow(render::IRenderer& renderer) {
    Stage stage(renderer, 17, 17, 2.5f, [](glm::vec2) { return 0.f; });
    stage.look({16, -2.5f, 20}, {16, 0, 16});
    auto& scene = stage.scene;
    auto& surface = scene.ground_surface;
    surface.step = 2.5f;
    surface.levels[0] = {16, 16, std::vector<GroundPoint>(17 * 17, {0, {0, -1, 0}, 0xffffffffu, {0, 0, 255, 0}}), {}};
    SnowInteraction interaction;
    interaction.prepare(scene, renderer, {16, 16}, 100, 0, 0, [](PowderField& field) {
        field.press({{16, 11}, {16, 21}, .45f, 1.f, 0.f, 1.f, 100});
    });
    GroundDraw terrain;
    glm::mat4 view(1), clip(1);
    view[1][1] = view[2][2] = -1;
    clip[0][0] = clip[1][1] = clip[2][2] = .01f;
    constexpr vec3 eye(16, -20, 16);
    terrain.prepare(renderer, scene, GroundVisibility(64, {}, eye, view, glm::mat4(1)), eye, clip);
    scene.snow_contacts = &interaction;
    scene.snow_ground = &terrain;
    require(scene.snow_rise({16, 16}) < -.15f && scene.snow_rise({20.5f, 16}) == 0,
            "the test bed was not pressed where the board lands");

    const Snow snow{.across = 16};
    const auto ground = stage.ground();
    PowderPlume powder(0, {.6f, -.8f, 0});
    powder.step(ground, {.velocity = {0, 8, 0}, .airborne = true});
    powder.step(ground, snow.board(16));
    detail::PlumePieces pieces;
    pieces.create(renderer, powder, stage.scene, stage.grid, stage.cover);
    std::size_t sunk = 0;
    for (unsigned i = 1; i <= 300; ++i) {
        powder.step(ground, snow.board(16));
        if (i % 25 || i > 200) continue;
        const auto shot = picture(stage, pieces, powder);
        for (const auto& grain : shot.grains) {
            if (!Picture::drawn(grain)) continue;
            const glm::vec2 at(grain.position.x, grain.position.z);
            require(grain.position.y < -scene.snow_rise(at) + .1f, "a grain showed below the pressed snow");
            sunk += grain.position.y > .05f;
        }
    }
    require(sunk > 100, "no grain fell below the ride surface into the pressed bed");

    const auto rested = picture(stage, pieces, powder);
    std::size_t deep = 0, level = 0;
    for (std::size_t i = 0; i < powder.clumps().size(); ++i) {
        const auto clump = rested.clump(i);
        if (!clump) continue;
        const glm::vec2 at(clump->centre.x, clump->centre.z);
        const float floor = -scene.snow_rise(at);
        // The wall of the bed is steep; judge the floor and the untouched snow.
        const auto flat = [&](glm::vec2 by) { return std::abs(-scene.snow_rise(at + by) - floor) < .005f; };
        if (!flat({.1f, 0}) || !flat({-.1f, 0}) || !flat({0, .1f}) || !flat({0, -.1f})) continue;
        require(std::abs(clump->centre.y - floor) < clump->radius + .006f,
                "a clump did not come to rest on the drawn snow");
        (floor > .15f ? deep : level) += 1;
    }
    require(deep > 10 && level > 3, "clumps did not rest both in the bed and on the level snow");

    // The patch moves on: some faces stay where they are in the pool, some
    // leave it and new ones join. It must read like a fresh upload of the mesh.
    auto creations = renderer.profile().bufferCreates;
    for (const float x : {20.f, 10.f, 18.f}) {
        const auto revision = terrain.powder_mesh()->revision();
        interaction.prepare(scene, renderer, {16, 16}, 100 + x, 0, 0, [x](PowderField& field) {
            field.press({{16, 11}, {16, 21}, .45f, 1.f, 0.f, 1.f, 100});
            field.press({{x, 11}, {x, 21}, .45f, 1.f, 0.f, 1.f, 100});
        });
        terrain.prepare(renderer, scene, GroundVisibility(64, {}, eye, view, glm::mat4(1)), eye, clip);
        require(terrain.powder_mesh() && terrain.powder_mesh()->revision() != revision, "the ground was not refined again");
        const auto moved = picture(stage, pieces, powder);
        require(renderer.profile().bufferCreates == creations, "a moved patch created a buffer");
        scene.airborne_snow.reset();
        require(same_picture(moved, picture(stage, powder)), "the kept ground faces differ from a fresh upload");
        creations = renderer.profile().bufferCreates; // The fresh scene made its own.
    }
}

void continuing_wake_leaves_both_sheets_of_the_crown(render::IRenderer& renderer) {
    auto stage = slope_stage(renderer, 0);
    stage.look({22, -1.5f, 26}, {22, -.5f, 20});
    const Snow snow{.across = 20};
    const auto ground = stage.ground();
    PowderPlume stopped(0, {.6f, -.8f, 0}), moving(0, {.6f, -.8f, 0});
    PowderPlume background(0, {.6f, -.8f, 0}, PowderPlume::Detail::background);
    constexpr float half_length = .72f, half_width = .13f, speed = 27.f;
    const auto deck = [&](float x, float travel) {
        auto board = snow.board(20 + x, {travel, 0, 0});
        board.radius = std::sqrt(4 * half_width * half_length / std::numbers::pi_v<float>);
        board.deck_half_length = {0, 0, half_length};
        return board;
    };
    background.step(ground, deck(0, speed));
    require(background.grains().size() >= 18 && background.grains().size() <= 23,
            "background wake no longer emits its reduced spray");

    stopped.step(ground, {.velocity = {0, 8, 0}, .airborne = true});
    moving.step(ground, {.velocity = {speed, 8, 0}, .airborne = true});
    for (unsigned tick = 0; tick <= 30; ++tick) {
        stopped.step(ground, deck(0, 0));
        moving.step(ground, deck(.01f * speed * tick, speed));
    }

    const auto crown = stopped.grains();
    require(crown.size() > 46500 && crown.size() < 47700,
            "hard landing did not throw both full rings after sun-side thinning");
    const auto halted = picture(stage, stopped), riding = picture(stage, moving);
    require(halted.grains.size() == crown.size(), "a live grain was left out of the picture");
    const auto high = [](const Picture& shot, std::size_t first, std::size_t end) {
        std::size_t count = 0;
        for (std::size_t i = first; i < end; ++i) {
            // Only the first ring can launch upward faster than 5.2 m/s.
            const auto& launch = shot.launches[i];
            count += launch.tick == 1 && launch.velocity.y <= -5.2f && Picture::drawn(shot.grains[i]) &&
                     shot.grains[i].position.y < -.55f;
        }
        return count;
    };
    const auto tall = high(halted, 0, 30000);
    std::size_t lower = 0;
    for (std::size_t i = crown.size() - 12000; i < crown.size(); ++i) {
        const float y = halted.grains[i].position.y;
        lower += Picture::drawn(halted.grains[i]) && y < -.07f && y > -.30f;
    }
    require(tall > 200 && high(halted, crown.size() - 12000, crown.size()) == 0 && lower > 2500,
            "the tall tongues did not rise ahead of a substantial lower sheet");
    const auto wake = std::ranges::count_if(moving.grains(), [](const auto& grain) { return grain.tick > 1; });
    require(wake > 8500, "fast board did not sustain the full plough spray");
    require(high(riding, 0, riding.grains.size()) >= tall && moving.grains().size() > crown.size() + 8500,
            "continuing contact erased the still-airborne crown before its wake developed");
}

void check_visible_grain_ranges(const PowderPlume& powder, std::size_t tick) {
    auto ranges = powder.visible_grain_ranges();
    for (auto range : ranges) {
        require(std::ranges::is_sorted(range, std::ranges::less{}, &PowderPlume::Launch::tick),
                "a wrapped grain range was not in chronological order");
    }
    auto expected = powder.grains() | std::views::filter([tick](const auto& grain) {
        return grain.tick < tick && tick - grain.tick < 450;
    });
    require(std::ranges::equal(ranges | std::views::join, expected, same_launch),
            "grain draw ranges changed storage order or included the wrong exposure ages");
}

void consecutive_crowns_survive_a_full_grain_wake(render::IRenderer& renderer) {
    auto stage = slope_stage(renderer, 0);
    stage.look({24, -1.5f, 28}, {24, -.5f, 20});
    const Snow snow{.across = 20};
    const auto ground = stage.ground();
    PowderPlume powder(0, {.6f, -.8f, 0});
    constexpr std::size_t first = 1, second = 21, third = 41, wake_end = 56;
    const auto route = [&](std::size_t tick) {
        if (tick + 1 == first || tick + 1 == second || tick + 1 == third)
            return PowderContact{.velocity = {0, 8, 0}, .airborne = true};
        if (tick > third && tick <= wake_end)
            return snow.board(28 + .08f * (tick - third), {8, 0, 0});
        return snow.board(tick < second ? 20.f : tick < third ? 24.f : 28.f);
    };
    const auto born_at = [&](std::size_t tick) {
        return std::ranges::count_if(powder.grains(), [tick](const auto& grain) { return grain.tick == tick; });
    };

    powder.seek(ground, first, route);
    check_visible_grain_ranges(powder, first);
    const auto first_count = born_at(first);
    const auto opening = powder.grains().first(powder.grains().size() / 64);
    const auto early = std::ranges::find_if(opening, [](const auto& grain) { return grain.velocity.y < -4.5f; });
    require(early != opening.end(), "first crown had no rising grain near its leading edge");
    const auto overwritten = *early;

    powder.seek(ground, second, route);
    const auto second_count = born_at(second);
    require(born_at(first) == first_count && second_count >= first_count * 95 / 100,
            "the second touchdown truncated the still-airborne first crown");

    powder.seek(ground, wake_end, route);
    const auto grains = powder.grains();
    check_visible_grain_ranges(powder, wake_end);
    require(grains.size() == powder.grain_capacity() && born_at(first) < first_count &&
            born_at(second) == second_count && born_at(third) >= second_count * 95 / 100,
            "the full wake did not replace the oldest part of the first crown before touching newer crowns");
    // No grain lives less than 1.1 s, so the replaced one was still in the air.
    require(find_launch(grains, overwritten) == grains.end() && wake_end - overwritten.tick < 110,
            "the grain wrap did not replace the oldest still-live launches");
    const auto wrapped = picture(stage, powder);
    for (std::size_t birth : {first, second, third}) {
        bool tall = false;
        for (std::size_t i = 0; i < wrapped.grains.size(); ++i) {
            const auto& launch = wrapped.launches[i];
            tall |= launch.tick == birth && launch.velocity.y <= -5.2f && Picture::drawn(wrapped.grains[i]) &&
                    wrapped.grains[i].position.y < -.25f;
        }
        require(tall, "a consecutive crown left no tall visible spray after the grain ring wrapped");
    }

    powder.seek(ground, first + 110, route);
    const auto late = picture(stage, powder);
    std::optional<PowderPlume::Launch> expiring;
    for (std::size_t i = 0; i < late.grains.size() && !expiring; ++i) {
        const auto& launch = late.launches[i];
        if (launch.tick == first && launch.luck < .05f && Picture::drawn(late.grains[i]) &&
            late.grains[i].position.y < -.25f) expiring = launch;
    }
    require(expiring.has_value(), "the oldest crown had no visible grain just before expiry");
    powder.seek(ground, first + 111, route);
    const auto gone = picture(stage, powder);
    for (std::size_t i = 0; i < gone.grains.size(); ++i)
        require(!same_launch(gone.launches[i], *expiring) || !Picture::drawn(gone.grains[i]),
                "an old grain stayed visible past its exposure lifetime");

    powder.seek(ground, first + 449, route);
    check_visible_grain_ranges(powder, first + 449);
    powder.seek(ground, first + 450, route);
    check_visible_grain_ranges(powder, first + 450);
}

void bare_edge_clips_launches_without_rerolling_the_crown() {
    const Snow full{.1f}, edge{.1f, true, .16f};
    const auto route = [&](std::size_t tick) {
        if (tick == 0) return PowderContact{.velocity = {8, 8.8f, 0}, .airborne = true};
        return full.board(0, {8, .8f, 0});
    };
    PowderPlume whole(0, {.6f, -.8f, 0}), clipped(0, {.6f, -.8f, 0});
    whole.seek(full.ground(), 1, route);
    const auto check_survivors = [&](auto original, auto on_snow) {
        std::size_t next = 0;
        for (const auto& launch : original) {
            if (launch.position.x > edge.snow_end) continue;
            require(next < on_snow.size(), "edge clipping lost a launch on snow");
            const auto& survivor = on_snow[next++];
            require(survivor.position == launch.position && survivor.velocity == launch.velocity &&
                    survivor.luck == launch.luck && survivor.tick == launch.tick,
                    "a rejected launch changed the next grain or clump in the crown");
        }
        require(next == on_snow.size() && next > 0 && next < original.size(),
                "edge clipping did not keep only launches starting on snow");
    };
    for (unsigned pass = 0; pass < 2; ++pass) {
        clipped.seek(edge.ground(), 1, route);
        check_survivors(whole.grains(), clipped.grains());
        check_survivors(whole.clumps(), clipped.clumps());
        clipped.seek(edge.ground(), 0, route);
    }
}

void clumps_can_land_on_an_upslope_bank(render::IRenderer& renderer) {
    constexpr vec3 centre(20, 0, 20);
    Stage stage(renderer, 160, 160, .25f, [](glm::vec2 at) {
        return -6.f * std::max(0.f, glm::distance(at, glm::vec2(20)) - .30f);
    });
    stage.look({20, -4, 25}, {20, -1, 20});
    const auto ground = stage.ground();
    PowderPlume powder(0, {.6f, -.8f, 0});
    PowderContact board{.center = centre, .edge = centre, .up = {0, -1, 0}, .radius = .3f};
    board.center.y = board.edge.y = ground.height(ground.context, {20, 20});
    powder.step(ground, {.velocity = {0, 8, 0}, .airborne = true});
    for (unsigned i = 0; i < 160; ++i) powder.step(ground, board);
    const auto shot = picture(stage, powder);
    std::size_t high = 0;
    for (std::size_t i = 0; i < powder.clumps().size(); ++i) {
        const auto clump = shot.clump(i);
        if (!clump) continue;
        const float bank = ground.height(ground.context, {clump->centre.x, clump->centre.z});
        // Six to one, the surface falls by 6r across a clump's own width.
        require(std::abs(clump->centre.y - bank) < 7 * clump->radius + .005f,
                "a clump did not come to rest on the upslope bank");
        high += clump->centre.y < -.8f;
    }
    require(high > 0, "upslope bank did not catch clumps high up");
}

// A rival who has thrown nothing must not cost a dispatch or a draw.
void an_empty_plume_submits_nothing(render::IRenderer& renderer) {
    auto stage = slope_stage(renderer, 0);
    stage.look({22, -2, 26}, {22, -.5f, 20});
    PowderPlume powder(0, {.6f, -.8f, 0}, PowderPlume::Detail::background);
    powder.step(stage.ground(), {.airborne = true});
    powder.step(stage.ground(), {.airborne = true});
    detail::PlumePieces pieces;
    pieces.create(renderer, powder, stage.scene, stage.grid, stage.cover);
    const auto before = renderer.profile().bufferUploadBytes;
    const auto sent = pieces.prepare(powder, stage.scene, stage.grid, stage.cover, powder.now());
    const auto drawn = pieces.drawn();
    require(!sent.clumps && !sent.grains && !drawn.clumps && !drawn.grains &&
            renderer.profile().bufferUploadBytes == before, "an empty plume still sent work to the GPU");
}

// The CPU drops a plume only when the kernels would have drawn none of it.
void a_plume_out_of_view_is_not_given_to_the_kernels(render::IRenderer& renderer) {
    auto stage = slope_stage(renderer, 0);
    const Snow snow{.across = 20};
    const auto ground = stage.ground();
    PowderPlume powder(0, {.6f, -.8f, 0});
    powder.step(ground, {.velocity = {0, 8, 0}, .airborne = true});
    for (unsigned i = 0; i < 20; ++i) powder.step(ground, snow.board(20));
    detail::PlumePieces pieces;
    pieces.create(renderer, powder, stage.scene, stage.grid, stage.cover);
    unsigned culled_grains = 0, culled_clumps = 0;
    const vec3 eye(20, -1.5f, 26);
    for (unsigned turn = 0; turn < 72; ++turn) {
        const float angle = turn * glm::radians(5.f);
        stage.look(eye, eye + vec3(std::sin(angle), 0, -std::cos(angle)));
        const auto sent = pieces.prepare(powder, stage.scene, stage.grid, stage.cover, powder.now());
        require(turn || (sent.grains && sent.clumps), "the plume ahead was culled");
        if (!sent.grains) {
            ++culled_grains;
            for (const auto range : powder.visible_grain_ranges())
                for (const auto& launch : range)
                    require(!reference::grain(stage.scene, launch, powder.wind(), powder.now()),
                            "a grain in view was culled with its plume");
        }
        if (!sent.clumps) {
            ++culled_clumps;
            const auto clip = stage.scene.lighting.projection * stage.scene.lighting.view;
            for (const auto& launch : powder.clumps()) {
                const auto clump = reference::clump(stage.scene, launch, powder.now());
                if (!clump) continue;
                for (const auto& corner : clump->corners) {
                    const auto at = clip * glm::vec4(corner.position, 1);
                    require(glm::any(glm::greaterThan(glm::abs(glm::vec3(at)), glm::vec3(at.w))),
                            "a clump in view was culled with its plume");
                }
            }
        }
    }
    require(culled_grains > 18 && culled_clumps > 18, "a plume behind the camera was not culled");
}

// The course's data has one copy: a second rider costs its own launches only,
// and drawing creates nothing.
void riders_share_the_course_data(render::IRenderer& renderer) {
    auto stage = slope_stage(renderer, 0);
    stage.look({22, -2, 26}, {22, -.5f, 20});
    const Snow snow{.across = 20};
    const auto ground = stage.ground();
    PowderPlume first(0, {.6f, -.8f, 0}, PowderPlume::Detail::background);
    PowderPlume second(0, {.6f, -.8f, 0}, PowderPlume::Detail::background);
    for (auto* powder : {&first, &second}) {
        powder->step(ground, {.velocity = {0, 8, 0}, .airborne = true});
        for (unsigned i = 0; i < 10; ++i) powder->step(ground, snow.board(20));
    }
    detail::PlumePieces one, other;
    one.create(renderer, first, stage.scene, stage.grid, stage.cover);
    other.create(renderer, second, stage.scene, stage.grid, stage.cover);
    const auto created = renderer.profile().bufferCreates;
    one.prepare(first, stage.scene, stage.grid, stage.cover, first.now());
    const auto before = renderer.profile().bufferUploadBytes;
    const auto sent = other.prepare(second, stage.scene, stage.grid, stage.cover, second.now());
    require(sent.grains && sent.clumps, "the second rider threw nothing");
    require(renderer.profile().bufferUploadBytes - before ==
                (second.grains().size() + second.clumps().size()) * sizeof(PowderPlume::Launch),
            "the second rider uploaded more than its launches");
    require(renderer.profile().bufferCreates == created, "drawing created a buffer");
}

// Snow that flies into the rider is hidden while it is inside him.
void the_rider_hides_the_snow_inside_him(render::IRenderer& renderer) {
    auto stage = slope_stage(renderer, 0);
    stage.look({20, -1, 23}, {20, -.5f, 20});
    const Snow snow{.across = 20};
    const auto ground = stage.ground();
    PowderPlume powder(0, {.6f, -.8f, 0});
    powder.step(ground, {.velocity = {0, 8, 0}, .airborne = true});
    for (unsigned i = 0; i < 20; ++i) powder.step(ground, snow.board(20));
    detail::PlumePieces pieces;
    pieces.create(renderer, powder, stage.scene, stage.grid, stage.cover);
    const auto open = picture(stage, pieces, powder);
    // A capsule standing in the crown.
    RiderBodyTick body;
    const vec3 low(20.3f, 0, 20), high(20.3f, -1.5f, 20);
    constexpr float radius = .25f;
    body.now.fill({low, high, radius});
    const auto hidden = picture(stage, pieces, powder, &body);
    const auto distance = [&](vec3 at) {
        const float along = std::clamp((at.y - low.y) / (high.y - low.y), 0.f, 1.f);
        return glm::distance(at, glm::mix(low, high, along));
    };
    std::size_t gone = 0;
    for (std::size_t i = 0; i < open.grains.size(); ++i) {
        const auto &before = open.grains[i], &after = hidden.grains[i];
        // A quad is centred half an exposure behind its grain.
        if (!Picture::drawn(before)) require(!Picture::drawn(after), "the rider made a hidden grain appear");
        else if (!Picture::drawn(after)) {
            require(distance(before.position) < radius + .06f, "a grain outside the rider vanished");
            ++gone;
        } else require(distance(before.position) > radius - .06f && before.position == after.position,
                       "a grain inside the rider was still drawn, or one outside moved");
    }
    require(gone > 100, "no grain flew into the capsule");
    require(same_picture(open, picture(stage, pieces, powder)), "the capsules stayed after the body was gone");
}

// Only new launches travel to the GPU. Whatever happened to the ring since
// the last picture, it must match a mirror that uploads the whole ring.
void mirrored_rings_follow_wraps_resets_and_seeks(render::IRenderer& renderer) {
    auto stage = slope_stage(renderer, 0);
    stage.look({22, -2, 26}, {22, -.5f, 20});
    const Snow snow{.across = 20};
    const auto ground = stage.ground();
    const auto route = [&](std::size_t tick) {
        if (tick % 20 == 0) return PowderContact{.velocity = {0, 8, 0}, .airborne = true};
        return snow.board(20 + .02f * float(tick % 200), {2, 0, 0});
    };
    PowderPlume powder(0, {.6f, -.8f, 0}, PowderPlume::Detail::background);
    detail::PlumePieces mirrored;
    mirrored.create(renderer, powder, stage.scene, stage.grid, stage.cover);
    std::size_t pictures = 0;
    const auto compare = [&](std::size_t tick) {
        powder.seek(ground, tick, route);
        const auto shot = picture(stage, mirrored, powder);
        const auto drawn = mirrored.drawn();
        std::size_t clumps = 0;
        const auto corners = detail::PlumePieces::clump_shape().size();
        for (std::size_t i = 0; i < shot.clumps.size(); i += corners) clumps += Picture::drawn(shot.clumps[i]);
        require(drawn.grains == std::size_t(std::ranges::count_if(shot.grains, Picture::drawn)) && drawn.clumps == clumps,
                "the reported counts are not what the picture shows");
        require(same_picture(shot, picture(stage, powder)),
                "the mirrored ring differs from a fresh upload of the plume");
        ++pictures;
    };
    // A landing throws more than the ring holds: skip, creep and wrap.
    for (std::size_t tick : {1, 2, 3, 9, 30, 31, 32, 100, 101, 180, 181}) compare(tick);
    require(powder.grains_launched() > 3 * powder.grain_capacity(), "the route did not wrap the grain ring");
    compare(40); // backwards: the plume resets and replays
    compare(41);
    powder.reset();
    compare(1);
    compare(2);
    require(pictures == 15, "a picture was skipped");
}

void a_long_carve_keeps_impact_and_carve_fragments(render::IRenderer& renderer) {
    auto stage = slope_stage(renderer, 0);
    stage.look({32, -12, 34}, {32, 0, 20});
    const Snow snow{.across = 20};
    const auto ground = stage.ground();
    const vec3 sun(.6f, -.8f, 0);
    PowderPlume rider(0, sun), background(0, sun, PowderPlume::Detail::background);
    constexpr std::size_t first_impact = 1, first_carve = 2, second_impact = 161;
    const auto route = [&](std::size_t tick) {
        if (tick + 1 == first_impact || tick + 1 == second_impact)
            return PowderContact{.velocity = {0, 8, 0}, .airborne = true};
        const float x = 20 + .08f * tick;
        if (tick == first_impact || tick == second_impact) return snow.board(x);
        auto board = snow.board(x, {8, 0, 0});
        board.radius = .15f;
        return board;
    };
    std::size_t next_tick = 0;
    const auto advance = [&] {
        const auto board = route(next_tick++);
        rider.step(ground, board);
        background.step(ground, board);
    };
    while (next_tick <= 180) advance();

    std::array<PowderPlume::Launch, 32> opening;
    require(rider.clumps().size() >= opening.size() && rider.clumps().front().tick == first_impact,
            "a long carve and another impact erased the first deposited crown");
    std::ranges::copy(rider.clumps().first(opening.size()), opening.begin());
    detail::PlumePieces pieces;
    pieces.create(renderer, rider, stage.scene, stage.grid, stage.cover);
    // A launch's clump in a picture of the rider as it is now.
    const auto find = [&](const Picture& shot, const PowderPlume::Launch& launch) -> std::optional<Picture::Clump> {
        const auto clumps = rider.clumps();
        const auto piece = find_launch(clumps, launch);
        if (piece == clumps.end()) return {};
        return shot.clump(std::size_t(piece - clumps.begin()));
    };
    const auto early = picture(stage, pieces, rider);
    const auto carved = std::ranges::find_if(rider.clumps(), [&](const auto& clump) {
        return clump.tick == first_carve && find(early, clump);
    });
    require(carved != rider.clumps().end(), "the long wake lost its earliest settled carve fragments");
    const auto carve_launch = *carved;

    std::size_t overwritten = 0;
    while (!overwritten && next_tick <= 300) {
        const auto before = rider.clumps().size();
        const auto tick = next_tick;
        advance();
        if (rider.clumps().size() != rider.clump_capacity()) continue;
        const auto emitted = std::size_t(std::ranges::count_if(rider.clumps(), [tick](const auto& clump) {
            return clump.tick == tick;
        }));
        overwritten = before + emitted - rider.clumps().size();
    }
    require(overwritten > 0 && overwritten < opening.size(), "the advancing carve did not cross the fragment ring boundary");
    const auto discarded = opening[overwritten - 1], impact_launch = opening[overwritten];
    require(find_launch(rider.clumps(), discarded) == rider.clumps().end(),
            "wrapping the fragment ring did not replace the oldest piece");
    const auto wrapped = picture(stage, pieces, rider);
    const auto impact = find(wrapped, impact_launch);
    require(impact && find(wrapped, carve_launch),
            "wrapping the fragment ring removed settled pieces beyond the overwrite boundary");
    require(std::ranges::none_of(background.clumps(), [](const auto& clump) { return clump.tick <= first_carve; }),
            "a background rider kept the full rider's older impact and carve fragments");

    PowderPlume replay(0, sun), background_only(0, sun, PowderPlume::Detail::background);
    replay.seek(ground, next_tick - 1, route);
    background_only.seek(ground, next_tick - 1, route);
    compare_plume_history(rider, replay);
    compare_plume_history(background, background_only);
    replay.reset();
    require(replay.grains().empty() && replay.clumps().empty() && replay.mist().empty(),
            "reset left part of the full wake behind");
    check_visible_grain_ranges(replay, 0);
    replay.seek(ground, next_tick - 1, route);
    compare_plume_history(rider, replay);

    constexpr std::size_t settled_life = 24000; // 240 seconds at 100 Hz.
    const auto idle = [&](std::size_t) { return snow.board(20); };
    // The pictures below borrow these two clumps' places in the ring.
    const vec3 rest = impact->centre;
    rider.seek(ground, first_impact + settled_life, idle);
    const auto limit = picture(stage, pieces, rider);
    const auto at_limit = find(limit, impact_launch);
    require(at_limit && glm::distance(at_limit->centre, rest) < 1e-4f,
            "old fragments moved or vanished while still within their settled lifetime");
    const auto carve_rest = find(limit, carve_launch);
    require(carve_rest.has_value(), "a younger fragment expired before the oldest");
    const vec3 carve_centre = carve_rest->centre;
    rider.seek(ground, first_impact + settled_life + 1, idle);
    const auto older = picture(stage, pieces, rider);
    const auto younger = find(older, carve_launch);
    require(!find(older, impact_launch) && younger && glm::distance(younger->centre, carve_centre) < 1e-4f,
            "settled pieces did not expire according to their individual launch times");
    rider.seek(ground, first_carve + settled_life + 1, idle);
    require(!find(picture(stage, pieces, rider), carve_launch),
            "the oldest settled carve piece stayed visible past expiry");
}

void a_full_carrier_wake_makes_room_for_impact_tails() {
    const Snow snow{};
    const auto ground = snow.ground();
    PowderPlume soft(0, {.6f, -.8f, 0}), hard(0, {.6f, -.8f, 0});
    constexpr float landing = 8.f;
    const auto rising_near_landing = [](void* value, std::size_t, std::span<const PowderPlume::Deposit> deposits,
                                        const RiderBodyTick*) {
        *static_cast<std::size_t*>(value) = std::ranges::count_if(deposits, [](const auto& deposit) {
            const glm::vec2 offset(deposit.position.x - landing, deposit.position.z);
            return deposit.velocity.y < -.8f && glm::dot(offset, offset) < .5f * .5f;
        });
    };
    std::size_t soft_rising, hard_rising;
    soft.set_flow_observer(&soft_rising, rising_near_landing);
    hard.set_flow_observer(&hard_rising, rising_near_landing);
    for (unsigned tick = 0; tick < 99; ++tick) {
        const auto board = snow.board(.08f * tick, {8, 0, 0});
        soft.step(ground, board);
        hard.step(ground, board);
    }
    soft.step(ground, {.velocity = {8, 0, 0}, .airborne = true});
    hard.step(ground, {.velocity = {8, 8, 0}, .airborne = true});
    soft.step(ground, snow.board(landing, {8, 0, 0}));
    hard.step(ground, snow.board(landing, {8, 0, 0}));
    require(hard_rising > soft_rising + 25, "rolling wake crowded out the impact's rising dust tails");
}

struct FlowLog {
    unsigned resets = 0, ticks = 0;
    unsigned first_push = 0, last_push = 0;
    bool empty_after_push = false;
    float total_amount = 0;

    static void observe(void* data, std::size_t tick, std::span<const PowderPlume::Deposit> deposit,
                        const RiderBodyTick*) {
        auto& log = *static_cast<FlowLog*>(data);
        if (tick == PowderPlume::flow_reset) {
            ++log.resets;
            log.ticks = log.first_push = log.last_push = 0;
            log.total_amount = 0;
            log.empty_after_push = false;
            return;
        }
        require(tick == log.ticks++, "dust advection missed a simulation tick");
        if (deposit.empty()) {
            log.empty_after_push |= log.total_amount > 0;
        } else {
            if (log.total_amount == 0) log.first_push = unsigned(tick);
            log.last_push = unsigned(tick);
            for (const auto& push : deposit) log.total_amount += push.amount;
        }
    }
};

void dust_trails_and_replay_seeks(render::IRenderer& renderer, PowderPlume::Detail detail) {
    auto stage = slope_stage(renderer, 0);
    stage.look({20, -2, 25}, {20, -.5f, 20});
    const Snow snow{.across = 20};
    const auto ground = stage.ground();
    const auto route = [&](std::size_t tick) {
        if (tick < 10) return PowderContact{.velocity = {0, 8, 0}, .airborne = true};
        return snow.board(20);
    };
    PowderPlume watched(0, {.6f, -.8f, 0}, detail), skipped(0, {.6f, -.8f, 0}, detail);
    FlowLog flow;
    skipped.set_flow_observer(&flow, FlowLog::observe);
    detail::PlumePieces pieces;
    pieces.create(renderer, watched, stage.scene, stage.grid, stage.cover);
    for (unsigned tick = 0; tick <= 45; ++tick) {
        watched.step(ground, route(tick));
        // Drawing poses particle tracks but must not advance the effect clock.
        if (tick % 3 == 0) picture(stage, pieces, watched);
    }
    const auto reference = picture(stage, pieces, watched);
    require(std::ranges::any_of(reference.grains, Picture::drawn), "the landing drew no spray");

    const auto eq = [&] {
        compare_plume_history(watched, skipped);
        require(same_picture(reference, picture(stage, skipped)), "seeking changed the picture of the wake");
    };
    skipped.seek(ground, 45, route);
    eq();
    require(flow.first_push == 10 && flow.last_push > 30, "clumps did not leave a dust tail after the crown");
    const float density = flow.total_amount;
    skipped.seek(ground, 45, route);
    eq();
    require(flow.total_amount == density, "holding a replay frame emitted the landing twice");
    skipped.seek(ground, 100, route);
    require(flow.empty_after_push, "dust model did not step after its last carrier settled");
    skipped.seek(ground, 5, route);
    require(skipped.clumps().empty() && flow.resets == 2, "rewind kept particles or dust from the future");
    skipped.seek(ground, 45, route);
    eq();
    require(flow.total_amount == density, "rewind changed the amount of dust injected into the volume");
    skipped.reset();
    require(flow.resets == 3 && flow.ticks == 0, "restart did not clear airborne dust immediately");
    skipped.seek(ground, 45, route);
    eq();
}
} // namespace

int main() {
    try {
        plough_respects_contact_and_surface();
        only_a_hard_landing_on_snow_makes_a_crown();
        sliding_impact_sweeps_the_deck_without_changing_the_fall();
        bare_edge_clips_launches_without_rerolling_the_crown();
        a_full_carrier_wake_makes_room_for_impact_tails();
        a_falling_body_throws_snow_where_it_lands();
        the_body_leaves_the_board_spray_alone();
        seeking_replays_a_tumble();

        // The flight, landing and look of the spray are the kernels'.
        bool skipped = false;
        for (const auto backend : {render::Backend::OpenGL, render::Backend::Vulkan}) {
            const auto owned = offscreen_renderer(backend);
            if (!owned) {
                skipped = true;
                continue;
            }
            auto& renderer = *owned;
            kernels_match_the_formulas_they_replaced(renderer);
            an_empty_plume_submits_nothing(renderer);
            a_plume_out_of_view_is_not_given_to_the_kernels(renderer);
            the_rider_hides_the_snow_inside_him(renderer);
            riders_share_the_course_data(renderer);
            crown_opens_settles_and_is_buried(renderer);
            grains_start_at_launch_drift_with_the_wind_and_stay_above_the_surface(renderer);
            spray_follows_the_displaced_snow(renderer);
            clumps_can_land_on_an_upslope_bank(renderer);
            continuing_wake_leaves_both_sheets_of_the_crown(renderer);
            consecutive_crowns_survive_a_full_grain_wake(renderer);
            mirrored_rings_follow_wraps_resets_and_seeks(renderer);
            a_long_carve_keeps_impact_and_carve_fragments(renderer);
            dust_trails_and_replay_seeks(renderer, PowderPlume::Detail::background);
            dust_trails_and_replay_seeks(renderer, PowderPlume::Detail::rider);
        }
        if (skipped) return 77;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
