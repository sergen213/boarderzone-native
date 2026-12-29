// Bough release and flight adapted from Wobble FX Snow at 23a6b012003b0ae1994ba65cafcb7a7c25182bf7,
// snow/docs/world/spruce.mjs and snow/docs/powder/grains.mjs.
// Copyright (c) 2026 dxu
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS
// FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
// COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER
// IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
// CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
#include "tree_snow.hpp"
#include "live_ride.hpp"
#include "ride_surface.hpp"
#include "snow.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <utility>

namespace boarder {
namespace {
constexpr float dt = .01f, fall_acceleration = 8.6f; // +Y down
constexpr float tau = 2 * std::numbers::pi_v<float>;
constexpr float minimum_impact_speed = 1.25f;
constexpr unsigned grain_limit = 1152, clump_limit = 192, dust_limit = 64;
constexpr unsigned pending_limit = 128;

struct Random {
    std::uint32_t bits;
    float next() {
        bits ^= bits << 13;
        bits ^= bits >> 17;
        bits ^= bits << 5;
        return float(bits >> 8) * 0x1p-24f;
    }
    float centered() { return next() - .5f; }
};

struct Bough {
    std::uint64_t due;
    glm::vec3 root, outward;
    float length, dip, load;
    Random random;
};

struct Piece {
    glm::vec3 at, speed;
    float size, age, life, luck;
    float damping = 1, fall_speed = 0, sail = 0;
    bool settled = false;
};

template<class Step>
void advance_pieces(std::vector<Piece>& pieces, Step remove_after_step) {
    auto next = pieces.begin();
    for (auto it = next; it != pieces.end(); ++it) {
        if (remove_after_step(*it)) continue;
        if (next != it) *next = std::move(*it);
        ++next;
    }
    pieces.erase(next, pieces.end());
}

// Size & profiles stay fixed, so only the used vertex/index prefixes upload.
struct Batch {
    render::DrawItem item;
    std::vector<render::Vertex> vertices;
    std::vector<std::uint32_t> indices;
    unsigned stride = 0, index_stride = 0, count = 0;

    void load(render::IRenderer& renderer, const char* label, unsigned limit, unsigned points,
              std::span<const unsigned> faces, render::BlendMode blend) {
        stride = points;
        index_stride = unsigned(faces.size());
        vertices.resize(limit * stride);
        indices.reserve(limit * index_stride);
        for (unsigned i = 0; i < limit; ++i)
            for (const auto index : faces) indices.push_back(i * stride + index);
        item.material.blend = blend;
        item.material.depthWrite = blend == render::BlendMode::Opaque;
        item.material.cull = render::CullMode::None;
        item.material.lit = blend == render::BlendMode::Opaque;
        item.mesh = renderer.createMesh({.vertices = vertices, .indices = indices, .dynamic = true, .debugName = label});
        if (!item.mesh) throw std::runtime_error("Cannot upload tree snow");
    }

    render::Vertex* next() { return vertices.data() + stride * count++; }

    void submit(render::IRenderer& renderer, float depth = 0) {
        if (!count) return;
        item.indexCount = count * index_stride;
        item.sortDepth = depth;
        renderer.updateMesh(item.mesh, std::span(vertices).first(count * stride), std::span(indices).first(item.indexCount));
        renderer.draw(item);
    }
};

constexpr std::array<unsigned, 12> grain_faces{0,1,2, 0,2,3, 0,3,4, 0,4,1};
constexpr std::array<unsigned, 24> clump_faces{0,2,4, 0,4,3, 0,3,5, 0,5,2,
                                              1,4,2, 1,3,4, 1,5,3, 1,2,5};
constexpr auto dust_faces = [] {
    std::array<unsigned, 72> faces{};
    for (unsigned i = 0; i < 8; ++i) {
        const unsigned a = 1 + i, b = 1 + (i + 1) % 8;
        const std::array wedge{0u, a, b, a, a + 8, b, b, a + 8, b + 8};
        std::copy(wedge.begin(), wedge.end(), faces.begin() + 9 * i);
    }
    return faces;
}();

constexpr std::array<glm::vec2, 8> circle{{{1,0},{.7071f,.7071f},{0,1},{-.7071f,.7071f},
                                          {-1,0},{-.7071f,-.7071f},{0,-1},{.7071f,-.7071f}}};

float view_depth(const render::SceneParams& camera, glm::vec3 at) {
    return -(camera.view * glm::vec4(at, 1)).z;
}

bool in_view(const glm::mat4& clip, glm::vec3 at, float margin) {
    const auto p = clip * glm::vec4(at, 1);
    return p.w > 0.f && std::abs(p.x) < p.w + margin && std::abs(p.y) < p.w + margin && std::abs(p.z) < p.w + margin;
}
} // namespace

struct TreeSnow::Data {
    const HeightField& grid;
    const render::SceneParams& camera;
    render::IRenderer& renderer;
    const float wind;
    std::uint64_t tick = 0;
    std::vector<std::size_t> unloaded;
    std::vector<Bough> pending;
    std::vector<Piece> grains, clumps, dust;
    std::vector<const Piece*> ordered_dust;
    Batch grain_mesh, clump_mesh, dust_mesh;

    Data(const CourseSource& source, const CourseScene& scene, float wind_speed)
        : grid(source.grid), camera(scene.lighting), renderer(source.renderer), wind(wind_speed) {}

    ~Data() {
        if (renderer.deviceLost()) return;
        for (const auto* batch : {&grain_mesh, &clump_mesh, &dust_mesh})
            if (batch->item.mesh) renderer.destroyMesh(batch->item.mesh);
    }

    void load() {
        pending.reserve(pending_limit);
        grains.reserve(grain_limit);
        clumps.reserve(clump_limit);
        dust.reserve(dust_limit);
        ordered_dust.reserve(dust_limit);
        grain_mesh.load(renderer, "Tree snow grains", grain_limit, 5, grain_faces, render::BlendMode::Additive);
        clump_mesh.load(renderer, "Tree snow clumps", clump_limit, 6, clump_faces, render::BlendMode::Opaque);
        dust_mesh.load(renderer, "Tree snow billows", dust_limit, 17, dust_faces, render::BlendMode::AlphaBlend);
    }

    float ground(glm::vec3 at) const { return float(ride_surface_height(grid, at.x, at.z)); }

    void shake(const TreeImpact& hit) {
        if (hit.approach_speed < minimum_impact_speed) return;
        const auto known = std::ranges::lower_bound(unloaded, hit.placement);
        if (known != unloaded.end() && *known == hit.placement) return;
        const auto box = hit.crown_high - hit.crown_low;
        if (pending_limit - pending.size() < 8 || box.y < .35f || std::max(box.x, box.z) < .25f) return;
        unloaded.insert(known, hit.placement);
        Random random{std::uint32_t(hit.placement) * 0x9e3779b9u | 1u};
        const float strength = glm::clamp((hit.approach_speed - minimum_impact_speed) / 9.f, .12f, 1.f);
        const auto crown = (hit.crown_low + hit.crown_high) * .5f;
        const auto contact = glm::clamp(hit.position, hit.crown_low, hit.crown_high);
        const float turn = std::atan2(contact.z - crown.z, contact.x - crown.x);
        const float bottom = std::min(hit.crown_high.y - .06f * box.y, contact.y + .35f * box.y);
        const float top = glm::mix(bottom, hit.crown_low.y, .55f + .4f * strength);
        const auto radius = glm::max(glm::vec2(box.x, box.z) * .5f, glm::vec2(.05f));
        const auto root = glm::mix(crown, contact, .18f);
        for (unsigned i = 0; i < 8; ++i) {
            // Top lets go first; later boughs carry more snow and reach further.
            const float tier = (float(i) + random.next()) / 8.f;
            const float angle = turn + float(i) * 2.39996f + random.centered() * .7f;
            const glm::vec3 out{std::cos(angle), 0, std::sin(angle)};
            const float reach = 1.f / glm::length(glm::vec2(out.x, out.z) / radius);
            const glm::vec3 base{root.x, glm::mix(top, bottom, tier), root.z};
            const float length = std::min(3.6f, reach * (.26f + .65f * tier) * (.65f + .35f * random.next()));
            const float load = (.4f + .7f * random.next()) * strength;
            const auto delay = 4u + i * 20u + unsigned(random.next() * 14.f);
            pending.push_back({tick + delay, base, out, length, .2f + .38f * tier, load, {random.bits}});
        }
    }

    void release(Bough bough) {
        auto& random = bough.random;
        const glm::vec3 across{-bough.outward.z, 0, bough.outward.x};
        const auto branch = [&](float along, float aside) {
            return bough.root + bough.outward * along + across * aside + glm::vec3(0, bough.dip * along, 0);
        };
        const float mass = bough.length * bough.load;
        const auto scatter = [&](auto& pieces, unsigned count, unsigned limit, bool solid) {
            count = std::min(count, limit - unsigned(pieces.size()));
            for (unsigned i = 0; i < count; ++i) {
                const float t = .25f + .75f * random.next();
                auto at = branch(bough.length * t, bough.length * .7f * random.centered() * (1.f - t * .5f));
                at.y -= .05f;
                if (at.y >= ground(at)) continue;
                const float puff = solid ? .5f : 1.1f;
                auto speed = bough.outward * (.3f + .7f * random.next()) +
                             glm::vec3{puff * random.centered(), .6f + 1.6f * random.next(), puff * random.centered()};
                const float luck = random.next();
                const float size = solid ? .011f + .044f * luck * luck * luck : .008f + .022f * luck * luck;
                Piece piece{at, speed, size, 0.f, solid ? 3.f : 1.1f + 3.4f * luck * luck, luck};
                if (!solid) {
                    const float heavy = .20f + .42f * luck * luck;
                    piece.damping = std::exp(-dt / heavy);
                    piece.fall_speed = .30f + 1.7f * heavy;
                    piece.sail = .95f - 1.1f * heavy;
                }
                pieces.push_back(piece);
            }
        };
        scatter(grains, 4 + unsigned(std::min(160.f, 90.f * mass)), grain_limit, false);
        scatter(clumps, 1 + unsigned(std::min(32.f, 24.f * mass)), clump_limit, true);
        for (unsigned i = 0; i < 3 && dust.size() < dust_limit; ++i) {
            auto at = branch(bough.length * (.43f + .35f * random.next()), bough.length * .25f * random.centered());
            if (at.y >= ground(at)) continue;
            const float luck = random.next();
            const glm::vec3 speed = bough.outward * .5f + glm::vec3{.35f * random.centered(), 1.5f, .35f * random.centered()};
            dust.push_back({at, speed, .16f + .20f * bough.length, 0, 2.5f + luck,
                            glm::clamp(mass * 1.1f, .10f, 1.6f) * (.6f + .4f * luck)});
        }
    }

    void step(const TreeImpact* hit) {
        ++tick;
        if (hit) shake(*hit);
        advance_pieces(grains, [&](auto& p) {
            p.age += dt;
            if (p.age >= p.life) return true;
            const glm::vec3 drift{.24f * wind * p.sail, p.fall_speed, 0};
            p.speed = glm::mix(drift, p.speed, p.damping);
            p.at += p.speed * dt;
            return p.at.y >= ground(p.at);
        });
        advance_pieces(clumps, [&](auto& p) {
            p.age += dt;
            if (p.age >= p.life) return true;
            if (p.settled) return false;
            p.at += p.speed * dt;
            p.at.y += .5f * fall_acceleration * dt * dt;
            p.speed.y += fall_acceleration * dt;
            const float floor = ground(p.at) - p.size * .3f;
            if (p.at.y >= floor) {
                p.at.y = floor;
                p.settled = true;
                p.life = p.age + 6.f;
            }
            return false;
        });
        advance_pieces(dust, [&](auto& p) {
            p.age += dt;
            if (p.age >= p.life) return true;
            constexpr float drag = .35f;
            const float swirl = .36f * std::sin(p.luck * 29.f + p.age * 4.f);
            p.speed.x += (wind * .38f - p.speed.x) * drag * dt;
            p.speed.z += (swirl - p.speed.z) * drag * dt;
            p.speed.y += (.16f + .9f * p.luck * (1.f - p.age / p.life) - p.speed.y) * dt;
            p.at += p.speed * dt;
            const float floor = ground(p.at) - (.16f + p.size * .45f);
            if (p.at.y > floor) {
                p.at.y = floor;
                p.speed.y = 0;
            }
            return false;
        });
        std::erase_if(pending, [&](const auto& bough) {
            if (bough.due > tick) return false;
            release(bough);
            return true;
        });
    }

    glm::vec3 light(glm::vec3 at) const {
        const auto sight = at - camera.cameraPosition;
        const float distance = glm::length(sight);
        const float to_sun = distance > 0 ? std::max(0.f, glm::dot(sight, -camera.sun.direction) / distance) : 0;
        const float squared = to_sun * to_sun;
        return particle_light(camera, at) + camera.sun.color * (.65f * squared * squared);
    }

    unsigned draw(render::IRenderer& target) {
        if (grains.empty() && clumps.empty() && dust.empty()) return 0;
        grain_mesh.count = clump_mesh.count = dust_mesh.count = 0;
        const auto clip = camera.projection * camera.view;
        const auto axes = SceneryFacingAxes(camera.view).camera;
        for (const auto& p : clumps) {
            if (!in_view(clip, p.at, .15f)) continue;
            const float spin = (p.settled ? p.life - 6.f : p.age) * (6.f + 16.f * p.luck) + p.luck * 40.f;
            const glm::vec3 x{std::cos(spin), std::sin(spin), 0};
            const glm::vec3 y{-x.y, x.x, 0};
            auto* out = clump_mesh.next();
            const std::array offsets{y, -y * .76f, x, -x * .85f, glm::vec3(0, 0, .91f), glm::vec3(0, 0, -.74f)};
            for (unsigned i = 0; i < offsets.size(); ++i) {
                out[i].position = p.at + offsets[i] * p.size;
                out[i].normal = glm::normalize(offsets[i]);
            }
        }
        clump_mesh.submit(target);

        for (const auto& p : grains) {
            if (!in_view(clip, p.at, .1f)) continue;
            auto* out = grain_mesh.next();
            const glm::vec2 velocity{glm::dot(p.speed, axes[0]), glm::dot(p.speed, axes[1])};
            const float length = glm::length(velocity);
            const auto heading = length > .001f ? velocity / length : glm::vec2{0, 1};
            const auto along = (axes[0] * heading.x + axes[1] * heading.y) * (p.size + length * .013f);
            const auto side = (axes[0] * -heading.y + axes[1] * heading.x) * p.size;
            const auto color = light(p.at);
            const float fade = std::min(1.f, (1.f - p.age / p.life) * 2.5f);
            out[0].position = p.at;
            out[0].color = particle_color(color, (.22f + .45f * p.luck) * fade);
            const std::array rim{along, side, -along, -side};
            for (unsigned i = 0; i < rim.size(); ++i) {
                out[i + 1].position = p.at + rim[i];
                out[i + 1].color = particle_color(color, 0);
            }
        }
        grain_mesh.submit(target);

        ordered_dust.clear();
        for (const auto& p : dust)
            if (in_view(clip, p.at, 3.f)) ordered_dust.push_back(&p);
        std::ranges::sort(ordered_dust, std::ranges::greater{}, [&](const Piece* p) { return view_depth(camera, p->at); });
        for (const auto* particle : ordered_dust) {
            const auto& p = *particle;
            const float expansion = .4f * p.age / (1.f + .35f * p.age);
            const float radius = p.size + expansion;
            const auto color = light(p.at) * glm::vec3(.93f, .97f, 1.f);
            const float dilution = p.size / radius;
            const float fade = std::min(p.age * 12.f, 1.f) * (1.f - p.age / p.life);
            const float density = std::min(.22f, .22f * p.luck * dilution * dilution * fade);
            auto* out = dust_mesh.next();
            out[0].position = p.at;
            out[0].color = particle_color(color, density);
            const auto middle = particle_color(color, density * .56f);
            const auto edge_color = particle_color(color, 0);
            const float floor = ground(p.at) - .015f;
            for (unsigned i = 0; i < circle.size(); ++i) {
                const float scallop = 1.f + .17f * std::sin(float(i) * 2.4f + p.luck * 15.f + p.age * 2.f);
                const auto offset = (axes[0] * circle[i].x + axes[1] * circle[i].y * .82f) * radius * scallop;
                auto inner = p.at + offset * .54f;
                auto outer = p.at + offset;
                inner.y = std::min(inner.y, floor);
                outer.y = std::min(outer.y, floor);
                out[i + 1].position = inner;
                out[i + 1].color = middle;
                out[i + 9].position = outer;
                out[i + 9].color = edge_color;
            }
        }
        if (!ordered_dust.empty()) dust_mesh.submit(target, view_depth(camera, ordered_dust.front()->at));
        return grain_mesh.count + clump_mesh.count + dust_mesh.count;
    }
};

TreeSnow::TreeSnow() = default;
TreeSnow::~TreeSnow() = default;

void TreeSnow::load(const CourseSource& source, const CourseScene& scene, float wind) {
    auto loaded = std::make_unique<Data>(source, scene, wind);
    loaded->load();
    data_ = std::move(loaded);
}

void TreeSnow::reset() {
    if (!data_) return;
    data_->tick = 0;
    data_->unloaded.clear();
    data_->pending.clear();
    data_->grains.clear();
    data_->clumps.clear();
    data_->dust.clear();
    data_->ordered_dust.clear();
}

void TreeSnow::step(const LiveRide& ride) {
    const auto& impact = ride.tree_impact();
    step(impact ? &*impact : nullptr);
}

void TreeSnow::step(const TreeImpact* impact) {
    if (data_) data_->step(impact);
}

unsigned TreeSnow::draw(render::IRenderer& renderer) { return data_ ? data_->draw(renderer) : 0; }
} // namespace boarder
