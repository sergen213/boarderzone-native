#include "lamp_halos.hpp"
#include "world_config.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace boarder {
namespace {
render::DrawItem lamp_sprite(render::MeshHandle mesh, render::TextureHandle texture,
                             const glm::mat3& axes, bool depth_test) {
    render::DrawItem sprite;
    sprite.mesh = mesh;
    sprite.model[2] = glm::vec4(axes[2], 0);
    auto& material = sprite.material;
    material.baseTexture = texture;
    // G 1003e85b–1003e91d: ONE/ONE, no depth write, and normal depth only for the glow.
    // The texture supplies the lamp colour; the point light does not tint it.
    material.blend = render::BlendMode::Sum;
    material.cull = render::CullMode::None;
    material.depthTest = depth_test;
    material.depthWrite = false;
    material.lit = false;
    material.fog = render::FogMode::None;
    return sprite;
}

void submit_lamp(render::IRenderer& renderer, render::DrawItem& sprite, const glm::mat3& axes,
                 const LampHalo& halo, glm::vec2 extent, float depth) {
    sprite.sortDepth = depth;
    sprite.model[3] = glm::vec4(halo.position, 1);
    sprite.model[0] = glm::vec4(axes[0] * extent.x, 0);
    sprite.model[1] = glm::vec4(axes[1] * extent.y, 0);
    renderer.draw(sprite);
}
} // namespace

void LampHalos::load(const CourseSource& source, CourseScene& scene) {
    // Light_Class installs the dazzle model in every weather.
    const std::span<const CourseLamp> lamps = scene.lamps;
    if (std::ranges::none_of(scene.lamp_carriers, [&](const LampCarrier& carrier) {
            return std::ranges::any_of(lamps.subspan(carrier.first_lamp, carrier.lamp_count), has_dazzle_source);
        })) return;
    const auto& settings = block(source.level, "Light_Class");
    // G 1003a7a4, 1003ad13 and 1003db30: the cap counts lamps, not layers.
    const float count = number(settings, "num_of_dazzles", 64);
    if (count < 0 || std::trunc(count) != count) throw std::runtime_error("Invalid lamp dazzle count");
    if (!count) return;
    const auto limit = std::size_t(std::min(count, float(scene.lamps.size())));
    selection_.load(limit, scene.lamp_carriers.size());
    centres_.reserve(limit);
    bias_ = number(settings, "dazzle_z_bias", .3f);
    // The original handler returns null for both requests with texturing off.
    if (scene.enable_texturing) {
        const auto textures = dazzle_textures(settings);
        const auto load = [&](const DazzleTextures::Request& request) {
            return source.textures.texture(request.name, request.format, request.extent, request.mipmaps);
        };
        glow_ = load(textures.glow);
        centre_ = textures.centre.name.empty() ? glow_ : load(textures.centre);
    } else {
        glow_ = centre_ = 0;
    }

    // Share one immutable quad. Updating a dynamic mesh would flush the GL scene queue.
    std::array<render::Vertex, 4> vertices;
    for (unsigned i = 0; i < vertices.size(); ++i) {
        const float u = float(i & 1), v = float(i >> 1);
        vertices[i].uv0 = {u, v};
        // G 1003c2fb–1003c3c3 / 1003e67c–1003e6fb put V=0 at lower eye Y.
        vertices[i].position = {u - .5f, v - .5f, 0};
    }
    quad_ = source.renderer.createMesh({.vertices = vertices, .indices = {},
                                        .topology = render::PrimitiveTopology::TriangleStrip,
                                        .debugName = "Lamp halo"});
    if (!quad_) throw std::runtime_error("Cannot upload lamp halo geometry");
}

unsigned LampHalos::draw_glows(render::IRenderer& renderer, const CourseScene& scene, DazzleProbes& probes,
                               float visibility_width) {
    centres_.clear();
    if (!quad_ || !scene.lamps_enabled) return 0;
    const auto& camera = scene.lighting;
    const auto cube = visibility_cube(camera.cameraPosition, visibility_width);
    const auto active = selection_.select(cube, scene.lamp_carriers, scene.lamps);
    if (active.empty()) return 0;

    const auto axes = glm::transpose(glm::mat3(camera.view));
    auto sprite = lamp_sprite(quad_, scene.enable_texturing ? glow_ : 0, axes, true);
    unsigned submitted = 0;
    for (const auto id : active) {
        const auto& halo = scene.lamps[id].halo;
        const auto eye = camera.view * glm::vec4(halo.position, 1);
        const auto sizes = dazzle_sizes(halo, eye);
        const auto glow = halo.glow.scale * sizes.glow;
        // The glow is clipped as geometry, not by the probe at its centre.
        if (glow.x && glow.y) {
            submit_lamp(renderer, sprite, axes, halo, glow, -eye.z);
            ++submitted;
        }
        // G 1003c802 tests the response, not either dimension. A zero-size
        // centre still contributes a row to the shared lamp/sun probe batch.
        if (!sizes.centre) continue;
        const auto row = probes.size();
        probes.append(camera.projection * eye, bias_);
        const auto extent = halo.centre.scale * sizes.centre;
        if (extent.x && extent.y) centres_.push_back({&halo, row, extent, -eye.z});
    }
    return submitted;
}

unsigned LampHalos::draw_centres(render::IRenderer& renderer, const CourseScene& scene, const DazzleProbes& probes) {
    if (centres_.empty()) return 0;
    const auto axes = glm::transpose(glm::mat3(scene.lighting.view));
    auto sprite = lamp_sprite(quad_, scene.enable_texturing ? centre_ : 0, axes, false);
    // G 1003d052/1003d0a2: the centre pass follows every glow and uses depth Always.
    unsigned submitted = 0;
    for (const auto& centre : centres_) {
        if (!probes.visible(centre.probe)) continue;
        submit_lamp(renderer, sprite, axes, *centre.halo, centre.extent, centre.depth);
        ++submitted;
    }
    return submitted;
}
} // namespace boarder
