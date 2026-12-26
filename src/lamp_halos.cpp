#include "lamp_halos.hpp"
#include "light_occlusion.hpp"
#include "world_config.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace boarder {
void LampHalos::load(const CourseSource& source, CourseScene& scene) {
    if (source.weather != "night" && source.weather != "sunset") return;
    if (std::ranges::none_of(scene.lamps, [](const CourseLamp& lamp) { return lamp.halo.glow.scale.x > 0; })) return;
    const auto& settings = block(source.level, "Light_Class");
    // G 1003a7a4, 1003ad13 and 1003db30: the cap counts lamps, not layers.
    const float count = number(settings, "num_of_dazzles", 64);
    if (count < 0 || std::trunc(count) != count) throw std::runtime_error("Invalid lamp dazzle count");
    if (!count) return;
    const auto limit = std::size_t(std::min(count, float(scene.lamps.size())));
    selection_.load(limit, scene.lamp_carriers.size());
    centres_.reserve(limit);
    bias_ = number(settings, "dazzle_z_bias", .3f);
    glow_ = source.textures.texture(text(settings, "dazzle_texture_name"), text(settings, "dazzle_texture_format", ""));
    const auto centre = text(settings, "dazzle_centre_texture_name", "");
    // G 1003e4f3–1003e551 reuses the glow if the centre has no texture name.
    centre_ = centre.empty() ? glow_ : source.textures.texture(centre, text(settings, "dazzle_centre_texture_format", ""));

    // Share one immutable quad. Updating a dynamic mesh would flush the GL scene queue.
    std::array<render::Vertex, 4> vertices;
    for (unsigned i = 0; i < vertices.size(); ++i) {
        const float u = float(i & 1), v = float(i >> 1);
        vertices[i].uv0 = {u, v};
        vertices[i].position = {u - .5f, .5f - v, 0};
    }
    quad_ = source.renderer.createMesh({.vertices = vertices, .indices = {},
                                        .topology = render::PrimitiveTopology::TriangleStrip,
                                        .debugName = "Lamp halo"});
    if (!quad_) throw std::runtime_error("Cannot upload lamp halo geometry");
}

unsigned LampHalos::draw(render::IRenderer& renderer, const CourseScene& scene, const LightOcclusion& occlusion,
                         const render::Rect& viewport, float visibility_width) {
    if (!quad_ || !scene.lamps_enabled) return 0;
    const auto& camera = scene.lighting;
    const auto cube = visibility_cube(camera.cameraPosition, visibility_width);
    const auto active = selection_.select(cube, scene.lamp_carriers, scene.lamps);
    if (active.empty()) return 0;

    render::DrawItem sprite;
    sprite.mesh = quad_;
    auto& material = sprite.material;
    // G 1003e782: white modulation. The streak's blue is in its texture;
    // the point-light colour is for lighting the ground and nearby objects.
    material.blend = render::BlendMode::Additive;
    material.cull = render::CullMode::None;
    material.depthTest = true;
    material.depthWrite = false;
    material.lit = false;
    material.fog = render::FogMode::None;
    const auto axes = glm::transpose(glm::mat3(camera.view));
    sprite.model[2] = glm::vec4(axes[2], 0);
    unsigned submitted = 0;
    const auto submit = [&](const LampHalo& halo, const LampHaloLayer& layer, float depth, float size) {
        sprite.sortDepth = depth;
        sprite.model[3] = glm::vec4(halo.position, 1);
        sprite.model[0] = glm::vec4(axes[0] * (size * layer.scale.x), 0);
        sprite.model[1] = glm::vec4(axes[1] * (size * layer.scale.y), 0);
        renderer.draw(sprite);
        ++submitted;
    };

    // G 1003ce01–1003cebb compact only the centre list. The glow keeps
    // its real depth and can straddle a clip plane even with its bulb out.
    centres_.clear();
    material.baseTexture = glow_;
    const auto inverse_projection = glm::inverse(camera.projection);
    for (auto id : active) {
        const auto& halo = scene.lamps[id].halo;
        const auto eye = camera.view * glm::vec4(halo.position, 1);
        const auto sizes = dazzle_sizes(halo, eye);
        if (glow_ && sizes.glow) submit(halo, halo.glow, -eye.z, sizes.glow);
        if (!centre_ || !sizes.centre || !halo.centre.scale.x || !halo.centre.scale.y) continue;
        const auto sample = dazzle_sample(camera.projection * eye, bias_, viewport, inverse_projection);
        if (sample && occlusion.visible(camera.cameraPosition + axes * *sample))
            centres_.push_back({&halo, -eye.z, sizes.centre});
    }

    // G 1003d052/1003d0a2: all glows precede the visible centres. The
    // latter have already passed their one probe. G 1003e91a selects
    // depth mode 7 (always) instead of 3 (LEqual), srDD_GL 10002720.
    material.baseTexture = centre_;
    material.depthTest = false;
    for (const auto& centre : centres_)
        submit(*centre.halo, centre.halo->centre, centre.depth, centre.size);
    return submitted;
}
} // namespace boarder
