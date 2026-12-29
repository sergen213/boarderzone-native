#include "snow_glints.hpp"
#include "world.hpp"

#include <cmath>
#include <glm/common.hpp>
#include <glm/geometric.hpp>

namespace boarder {
namespace {
constexpr float cell_size = 2.f;
constexpr float reach = 24.f; // At most 25 x 25 world cells, regardless of output size.
constexpr float lift = .018f; // +Y points down; subtract from the actual receiver plane.

std::uint32_t mix_bits(std::uint32_t word) {
    word ^= word >> 16;
    word *= 0x7feb352du;
    word ^= word >> 15;
    word *= 0x846ca68bu;
    return word ^ (word >> 16);
}

glm::vec2 fractions(std::uint32_t word) {
    return glm::vec2(word & 0xffffu, word >> 16) * (1.f / 65536.f);
}

bool inside(glm::vec2 point, glm::vec2 extent) {
    return point.x >= 0 && point.y >= 0 && point.x < extent.x && point.y < extent.y;
}

struct Receiver {
    glm::uvec2 cell;
    glm::vec2 local;
    bool upper;
    const GroundPoint &origin, &east, &south;

    // The terrain strip joins (+1,0) and (0,+1); either half has its
    // own plane, and it's this plane (not the spline) that writes depth.
    Receiver(const GroundLattice& ground, glm::vec2 uv)
        : Receiver(ground, uv, glm::uvec2(uv)) {}

    float height() const {
        return origin.height + (east.height - origin.height) * local.x +
                               (south.height - origin.height) * local.y;
    }

    glm::vec2 slopes(float step) const {
        return glm::vec2(east.height - origin.height, south.height - origin.height) / (upper ? -step : step);
    }

    float snow(const GroundLattice& ground, const GroundSurface& surface, const SnowCover& cover) const {
        const auto x = cell.x, z = cell.y;
        const auto paint = GroundPair::choose(ground.at(x, z + 1).paint, ground.at(x + 1, z + 1).paint,
                                              ground.at(x, z).paint, ground.at(x + 1, z).paint);
        const auto softness = [&](unsigned id) { return surface.palette[id].void_surface ? 0.f : cover.softness[id]; };
        const float base = softness(paint.base), overlay = softness(paint.overlay);
        if (paint.base == paint.overlay) return base;
        const auto at = [&](const GroundPoint& point) {
            const auto weights = paint.weights(point.paint);
            return (base * weights[0] + overlay * weights[1]) / 255.f;
        };
        const float a = at(origin);
        return a + (at(east) - a) * local.x + (at(south) - a) * local.y;
    }

private:
    Receiver(const GroundLattice& ground, glm::vec2 uv, glm::uvec2 cell)
        : Receiver(ground, cell, uv - glm::vec2(cell)) {}

    Receiver(const GroundLattice& ground, glm::uvec2 index, glm::vec2 uv)
        : cell(index), local(uv), upper(uv.x + uv.y > 1.f),
          origin(ground.at(cell.x + upper, cell.y + upper)),
          east(ground.at(cell.x + !upper, cell.y + upper)),
          south(ground.at(cell.x + upper, cell.y + !upper)) {
        if (upper) local = 1.f - local;
    }
};

float facet_response(glm::vec3 normal, glm::vec3 towards_sun, glm::vec3 towards_eye, std::uint32_t seed) {
    // Like Wobble FX's sparkle layer, one crystal presents several faces.
    // Transform the half vector once, then take the brightest reflection.
    // A single random face rarely lines up in the narrow downhill view.
    const auto tangent = glm::normalize(glm::vec3(-normal.y, normal.x, 0.f));
    const auto aim = glm::normalize(towards_sun + towards_eye);
    const glm::vec2 side(glm::dot(aim, tangent), glm::dot(aim, glm::cross(normal, tangent)));
    const float up = glm::dot(aim, normal);
    float alignment = 0;
    for (unsigned face = 0; face < 5; ++face) {
        seed = mix_bits(seed ^ 0xd593c25du);
        const auto tilt = fractions(seed) * 2.f - 1.f;
        const float tilt2 = glm::dot(tilt, tilt);
        if (tilt2 >= 1.f) continue;
        const float match = up * std::sqrt(1.f - .81f * tilt2) + .90f * glm::dot(side, tilt);
        alignment = glm::max(alignment, match);
    }
    return glm::smoothstep(.970f, .997f, alignment);
}
} // namespace

constexpr std::array<std::uint32_t, SnowGlints::capacity * SnowGlints::indices_per_glint> SnowGlints::indices_ = [] {
    std::array<std::uint32_t, capacity * indices_per_glint> indices{};
    for (unsigned i = 0, next = 0; i < capacity; ++i) {
        const unsigned center = i * vertices_per_glint;
        for (unsigned j = 0; j < 4; ++j) {
            indices[next++] = center;
            indices[next++] = center + 1 + j;
            indices[next++] = center + 1 + (j + 1) % 4;
        }
    }
    return indices;
}();

void SnowGlints::load(const CourseSource& source) {
    draw_.material.blend = hr::render::BlendMode::Additive;
    draw_.material.cull = hr::render::CullMode::None;
    draw_.material.lit = false;
    draw_.material.depthWrite = false;
    draw_.mesh = source.renderer.createMesh({.vertices = vertices_, .indices = indices_, .dynamic = true,
                                             .debugName = "Snow glints", .retainUpdates = true, .fixedIndices = true});
}

unsigned SnowGlints::prepare(hr::render::IRenderer& renderer, const CourseScene& scene, const SnowCover& cover,
                             int width, int height) {
    draw_.indexCount = 0;
    const auto& surface = scene.ground_surface;
    const auto& ground = surface.levels.front();
    const auto& camera = scene.lighting;
    const auto sun_color = camera.sun.color;
    if (!draw_.mesh || width <= 0 || height <= 0 || ground.points.empty() ||
        glm::max(sun_color.r, glm::max(sun_color.g, sun_color.b)) <= 0 ||
        camera.sun.direction == glm::vec3(0.f)) return 0;

    const auto eye = camera.cameraPosition;
    const glm::vec2 eye_xz(eye.x, eye.z);
    const glm::vec2 extent = glm::vec2(ground.columns, ground.rows) * surface.step;
    if (inside(eye_xz, extent) && eye.y >= Receiver(ground, eye_xz / surface.step).height()) return 0;
    const auto low = glm::max(eye_xz - reach, glm::vec2(0.f));
    const auto high = glm::min(eye_xz + reach, extent);
    if (low.x >= high.x || low.y >= high.y) return 0;
    const glm::uvec2 first(low / cell_size), last(high / cell_size);
    const auto clip_from_world = camera.projection * camera.view;
    const auto sun = glm::normalize(-camera.sun.direction);
    const auto rgb = vertex_color(sun_color) & 0x00ffffffu;

    // Keep the halo on the same finest-stride triangle that the terrain draws,
    // allowing for the snapped band cut and seam when coarser levels are active.
    const glm::vec2 forward(-camera.view[0][2], -camera.view[2][2]);
    const float heading_length = glm::length(forward);
    const bool coarse = scene.ground_detail.levels() > 1 && heading_length > 0.f;
    const float fine_limit = scene.ground_detail.middle * heading_length - 2.f * surface.step;
    const glm::vec2 heading = coarse ? forward / heading_length : glm::vec2(0.f);

    unsigned count = 0;
    for (unsigned z = first.y; z <= last.y && count < capacity; ++z) {
        for (unsigned x = first.x; x <= last.x && count < capacity; ++x) {
            const auto seed = mix_bits(x * 0x9e3779b9u ^ z * 0x85ebca6bu ^ 0x5da97f2du);
            if ((seed & 3u) == 0) continue;
            const auto xz = (glm::vec2(x, z) + fractions(mix_bits(seed))) * cell_size;
            const auto offset = xz - eye_xz;
            if (!inside(xz, extent) || glm::dot(offset, offset) >= reach * reach) continue;
            const float band = coarse ? glm::smoothstep(0.f, 3.f, fine_limit - glm::dot(offset, heading)) : 1.f;
            if (band == 0.f) continue;

            const Receiver face(ground, xz / surface.step);
            const glm::vec3 center(xz.x, face.height() - lift, xz.y);
            const auto delta = eye - center;
            const float distance2 = glm::dot(delta, delta);
            if (!(distance2 > 2.25f && distance2 < reach * reach)) continue;
            const auto clip = clip_from_world * glm::vec4(center, 1.f);
            const float edge = glm::max(std::abs(clip.x), std::abs(clip.y));
            if (!(edge < clip.w && std::abs(clip.z) < clip.w)) continue;

            // The radius fade is already zero when the receiver clips the
            // diamond this close to a triangle edge. Skip the facet sampling.
            const float clearance = surface.step * glm::min(glm::min(face.local.x, face.local.y),
                                                             1.f - face.local.x - face.local.y);
            const float radius_limit = .95f * clearance;
            if (radius_limit <= .025f) continue;
            const auto slopes = face.slopes(surface.step);
            const auto normal = glm::normalize(glm::vec3(slopes.x, -1.f, slopes.y));
            const float incoming = glm::dot(normal, sun);
            if (incoming <= .05f) continue;
            const float distance = std::sqrt(distance2);
            const auto eye_ray = delta / distance;
            const float outgoing = glm::dot(normal, eye_ray);
            if (outgoing <= .04f) continue;
            const float reflection = facet_response(normal, sun, eye_ray, seed);
            if (reflection == 0.f) continue;

            const float visibility = scene.trail_shadows.visibility(xz.x, xz.y);
            if (visibility <= .75f) continue;
            const float snow = glm::min(cover.at(xz.x, xz.y), face.snow(ground, surface, cover));
            if (snow <= 0.f) continue;

            // A soft diamond on one face. Shrink rather than extrapolating
            // over a crease, material edge, or outside the ground lattice.
            const float radius = glm::min(.09f + .06f * fractions(mix_bits(seed ^ 0x349a3ce3u)).x, radius_limit);
            // Firm, shallow snow still contains ice. Only fade at bare patches,
            // unlike the deep powder needed for the spray emitter.
            const float opacity = reflection * band * glm::smoothstep(0.f, .25f, snow) *
                                  glm::smoothstep(.75f, .98f, visibility) * glm::smoothstep(.05f, .35f, incoming) *
                                  glm::smoothstep(.04f, .18f, outgoing) * glm::smoothstep(.025f, .075f, radius) *
                                  glm::smoothstep(1.5f, 4.f, distance) * (1.f - glm::smoothstep(13.f, reach, distance)) *
                                  (1.f - glm::smoothstep(.94f, 1.f, edge / clip.w));
            const auto alpha = std::uint32_t(opacity * 255.f);
            if (!alpha) continue;

            auto* vertices = vertices_.data() + vertices_per_glint * count++;
            vertices[0].position = center;
            vertices[0].color = rgb | (alpha << 24);
            const glm::vec2 rim[]{{radius, 0}, {0, radius}, {-radius, 0}, {0, -radius}};
            for (unsigned i = 0; i < 4; ++i) {
                vertices[i + 1].position = center + glm::vec3(rim[i].x, glm::dot(rim[i], slopes), rim[i].y);
                vertices[i + 1].color = rgb;
            }
        }
    }
    if (count) {
        draw_.indexCount = count * indices_per_glint;
        renderer.updateMesh(draw_.mesh, std::span(vertices_).first(count * vertices_per_glint), {});
    }
    return count;
}

void SnowGlints::draw(hr::render::IRenderer& renderer) const {
    if (draw_.indexCount) renderer.draw(draw_);
}
} // namespace boarder
