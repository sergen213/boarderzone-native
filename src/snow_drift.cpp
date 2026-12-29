#include "snow_drift.hpp"
#include "ride_surface.hpp"
#include "snow.hpp"
#include "world_config.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace boarder {
namespace {
constexpr float cell_size = 6.f;
constexpr int radius = 8;
constexpr float horizon = radius * cell_size;
constexpr unsigned diameter = 2 * radius + 1;
constexpr unsigned repeat = 256;

// One jittered plume per moving world cell. Repeat the pattern at exactly
// the displacement wrap, so neither a seek nor a camera move reseeds it.
std::uint32_t cell_pattern(int column, int row) {
    auto bits = std::uint32_t(row) * repeat + std::uint32_t(column) % repeat;
    bits = (bits ^ (bits >> 16)) * 0x7feb352du;
    bits = (bits ^ (bits >> 15)) * 0x846ca68bu;
    return bits ^ (bits >> 16);
}
} // namespace

void SnowDrift::load(const CourseSource& source) {
    const auto mesh = read_settings(source.game.require("data/snow_effect/particles/snow_dust_mesh_config.txt"));
    // G 10074bb0 registers the shared particle mesh, not a wind simulation.
    // Its base enables it by default; 10074bff and 10074d48 supply the
    // budget and pixel format when a configuration omits those keys.
    if (!number(mesh, "thingie_enabled", 1)) return;
    const auto limit = number(mesh, "max_items", 400);
    if (!(limit >= 1 && limit <= 16384 && std::floor(limit) == limit))
        throw std::runtime_error("Invalid snow dust limit");
    std::vector<std::uint32_t> indices;
    prepare_quads(vertices_, indices, std::min(diameter * diameter, unsigned(limit)));
    // G 10070345 skips the texture lookup for an untextured mesh.
    const auto texture = text(mesh, "texture_file", "");
    if (!texture.empty()) drift_.material.baseTexture = source.textures.texture(texture, text(mesh, "texture_format", "4444"));
    drift_.material.blend = render::BlendMode::AlphaBlend;
    drift_.material.depthWrite = false;
    drift_.material.cull = render::CullMode::None;
    drift_.material.lit = false;
    drift_.mesh = source.renderer.createMesh({.vertices = vertices_, .indices = indices, .dynamic = true,
                                              .debugName = "Drifting snow", .retainUpdates = true, .fixedIndices = true});
    if (!drift_.mesh) throw std::runtime_error("Cannot upload drifting snow");
}

unsigned SnowDrift::draw(render::IRenderer& renderer, const render::SceneParams& camera, const HeightField& terrain,
                         const SnowCover& cover, double seconds, float wind) {
    if (!wind || !drift_.mesh) return 0;
    const auto eye = camera.cameraPosition;
    if (eye.x < -horizon || eye.x > terrain.columns * terrain.spacing + horizon ||
        eye.z < -horizon || eye.z > terrain.rows * terrain.spacing + horizon) return 0;
    const auto clip = camera.projection * camera.view;
    const glm::vec3 right(camera.view[0][0], 0, camera.view[2][0]);
    // Air close to the ground travels more slowly than the falling flakes.
    const float travel = float(std::fmod(seconds * wind * .3, repeat * cell_size));
    const float strength = std::sqrt(std::min(std::abs(wind) / 20.f, 1.f));
    const int column = int(std::floor((eye.x - travel) / cell_size));
    const int row = int(std::floor(eye.z / cell_size));
    const auto softness = [&](glm::vec3 p) {
        if (p.x < 0 || p.z < 0 || p.x >= terrain.columns * terrain.spacing || p.z >= terrain.rows * terrain.spacing)
            return 0.f;
        return cover.at(p.x, p.z);
    };

    unsigned count = 0;
    const auto capacity = vertices_.size() / 4;
    for (int z = row - radius; z <= row + radius && count < capacity; ++z) {
        for (int x = column - radius; x <= column + radius && count < capacity; ++x) {
            const auto pattern = cell_pattern(x, z);
            const auto fraction = [&](int shift) { return float((pattern >> shift) & 255u) / 255.f; };
            glm::vec3 center(x * cell_size + travel + 1 + 4 * fraction(0), 0, z * cell_size + 1 + 4 * fraction(8));
            const float dx = center.x - eye.x, dz = center.z - eye.z;
            if (dx * dx + dz * dz >= horizon * horizon) continue;
            const float snow = softness(center);
            if (!snow) continue;
            const float ground = float(ride_surface_height(terrain, center.x, center.z));
            center.y = ground - .35f;
            const auto projected = clip * glm::vec4(center, 1);
            if (std::abs(projected.x) > projected.w || std::abs(projected.y) > projected.w ||
                std::abs(projected.z) > projected.w) continue;
            const glm::vec3 sight(dx, center.y - eye.y, dz);
            const float distance = glm::length(sight);
            const float fade = std::min({1.f, (distance - 8.f) / 6.f, (horizon - distance) / 16.f});
            if (fade <= 0) continue;

            // Stretch along the projected wind, following the grade at both
            // tips. Fade out at breaks in the slope rather than bridging air.
            const auto spread = right * ((.75f + .65f * fraction(16)) * (1 + strength * std::abs(right.x)));
            auto left = center - spread, right_tip = center + spread;
            const float powder = std::min({snow, softness(left), softness(right_tip)});
            if (!powder) continue;
            left.y = float(ride_surface_height(terrain, left.x, left.z)) - .04f;
            right_tip.y = float(ride_surface_height(terrain, right_tip.x, right_tip.z)) - .04f;
            const float gap = std::abs(.5f * (left.y + right_tip.y) + .04f - ground);
            // Long gust lanes move with the cells, staying coherent through
            // a camera move or seek. The gust period divides the travel wrap.
            constexpr unsigned gust_period = repeat / 16;
            constexpr float gust_angle = 2.f * std::numbers::pi_v<float> / gust_period;
            const float lane = float((unsigned(x) + 3u * unsigned(z)) % gust_period);
            const float swell = .75f + .25f * std::sin(gust_angle * (lane + .5f * fraction(24)));
            const float opacity = std::min(.36f, .7f * powder * strength * swell * fade * (1 - 4 * gap));
            if (opacity < 1.f / 255) continue;

            const glm::vec3 rise(0, -.4f - .55f * strength * swell, 0);
            auto* quad = vertices_.data() + 4 * count;
            quad[0].position = left + rise;
            quad[1].position = right_tip + rise;
            quad[2].position = left;
            quad[3].position = right_tip;
            // Preserve sky and local lamps. Only boost the directional light
            // when it passes through the veil towards the eye, not when it
            // illuminates the snow from behind the camera.
            const float toward = std::max(0.f, glm::dot(sight, -camera.sun.direction) / distance);
            const float forward = toward * toward;
            const auto light = particle_light(camera, center) + (.6f * forward * forward) * camera.sun.color;
            const auto color = particle_color(light, opacity);
            for (unsigned i = 0; i < 4; ++i) quad[i].color = color;
            ++count;
        }
    }
    if (count) {
        drift_.indexCount = count * 6;
        renderer.updateMesh(drift_.mesh, std::span(vertices_).first(count * 4), {});
        renderer.draw(drift_);
    }
    return count;
}
} // namespace boarder
