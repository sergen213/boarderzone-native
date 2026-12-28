#include "sun_flare.hpp"
#include "dazzle.hpp"
#include "ride_forces.hpp"
#include "world_config.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace boarder {
namespace {
// The view, marker and white-out paths accumulate in different orders. A
// float store before the end of a row can move a probe onto a clip plane.
struct FlareProducts {
    glm::dvec4 x, y, z, w;

    FlareProducts(const glm::mat4& matrix, const glm::vec4& point)
        : x(glm::dvec4(matrix[0]) * double(point.x)), y(glm::dvec4(matrix[1]) * double(point.y)),
          z(glm::dvec4(matrix[2]) * double(point.z)), w(glm::dvec4(matrix[3]) * double(point.w)) {}

    glm::vec4 eye() const { // G 1003f380
        return {float(z.x + y.x + w.x + x.x), float(z.y + y.y + x.y + w.y),
                float(z.z + y.z + x.z + w.z), float(z.w + y.w + x.w + w.w)};
    }

    glm::vec4 marker() const { // G 1003bd7a
        return {float(y.x + z.x + w.x + x.x), float(y.y + x.y + z.y + w.y),
                float(y.z + x.z + z.z + w.z), float(y.w + x.w + z.w + w.w)};
    }

    glm::vec2 screen_position() const { // G 1003d261
        const glm::vec4 clip(w + z + y + x);
        return {clip.x / clip.w, clip.y / clip.w};
    }
};
} // namespace

void SunFlareOptics::read(const std::vector<Setting>& light) {
    // G 1003ad70–1003bc94 registers seven slots. Count is a length, not a last index.
    const float count = number(light, "sun_flare_count", 0);
    if (count < 0 || count > max_layers || std::trunc(count) != count)
        throw std::runtime_error("Invalid sun_flare_count");
    count_ = unsigned(count);
    if (!count_) {
        history_.clear();
        oldest_ = sum_ = 0;
        return;
    }
    for (unsigned i = 0; i < count_; ++i) {
        const auto suffix = std::to_string(i);
        layers_[i] = {number(light, "sun_flare_size_" + suffix, 0),
                      number(light, "sun_flare_location_" + suffix, 0),
                      vector3(light, "sun_flare_gradient_" + suffix, glm::vec3(1))};
    }
    direction_ = vector3(light, "sun_flare_direction", {0, 0, 1});
    // G 1003c9bb–1003ca12 uses HTL Inv_Sqrt. Y consumes the result
    // directly; X and Z use its stored single-precision value.
    if (direction_ != glm::vec3(0)) {
        const glm::dvec3 d(direction_);
        const double inverse = ride_inverse_root(float((d.z * d.z + d.y * d.y) + d.x * d.x));
        direction_ = {direction_.x * float(inverse), float(d.y * inverse), direction_.z * float(inverse)};
    }
    sample_radius_ = number(light, "sun_flare_sample_area", 0) * .5f;
    bias_ = number(light, "dazzle_z_bias", .3f);
    white_out_ = number(light, "sun_flare_white_out", .3f);
    white_out_size_ = number(light, "sun_flare_white_out_size", 2);
    const float frames = number(light, "sun_flare_filter", 5);
    // Bound allocations from course files to one MiB of sample history.
    if (frames < 1 || frames > 1'048'576 || std::trunc(frames) != frames)
        throw std::runtime_error("Invalid sun_flare_filter");
    history_.assign(unsigned(frames), 0);
    oldest_ = sum_ = 0;
}

SunFlareOptics::Projection SunFlareOptics::project(const render::SceneParams& camera, int width, int height,
                                                  float visibility_width, DazzleProbes& probes) const {
    Projection sun{};
    sun.first_probe = probes.size();
    if (!count_) return sun;
    // G 1003c933–1003cad3: use the flare's own direction and 90% of the
    // scenery cube width, independent of the sun light and the camera far plane.
    const float distance = .9f * visibility_width;
    const auto& origin = camera.cameraPosition;
    // Only the Y product survives unrounded until the camera addition.
    const glm::vec4 position(origin.x + direction_.x * distance,
                             float(origin.y + double(direction_.y) * distance),
                             origin.z + direction_.z * distance, 1);
    const auto eye = FlareProducts(camera.view, position).eye();
    const FlareProducts projected(camera.projection, eye);
    const auto clip = projected.marker();
    // G 1003cb0f–1003cdfc: centre, four cardinal offsets, four .7 diagonals.
    // Test each anchor independently: some may survive beyond the screen edge.
    // G 1003f500 multiplies by a double and stores the offset as float.
    const float radius = sample_radius_, diagonal = float(.7 * radius);
    const glm::vec2 offsets[] = {{-radius, 0}, {radius, 0}, {0, -radius}, {0, radius},
                                 {diagonal, diagonal}, {-diagonal, diagonal},
                                 {-diagonal, -diagonal}, {diagonal, -diagonal}};
    // G 1003ce01 appends the nine probes to the lamp list. The one
    // depth bias loaded at 1003bd50 applies to every entry in that list.
    probes.append(clip, bias_);
    // Form each anchor in eye space before projection. Adding separately
    // projected offsets can move an exact clip-plane hit one float inside.
    for (const auto offset : offsets)
        probes.append(FlareProducts(camera.projection, eye + glm::vec4(offset, 0, 0)).marker(), bias_);

    if (std::abs(clip.z) >= clip.w) return sun;
    sun.depth = -eye.z;
    sun.basis = glm::transpose(glm::mat3(camera.view));
    sun.axis = camera.cameraPosition + sun.basis[2] * eye.z;
    sun.offset = {eye.x, eye.y};
    // G 1003d680: half extents size/640 and size/480 in clip space. Keep
    // the original vertical scale and square pixels in a wider or taller view.
    sun.half_extent = clip.w / (480 * camera.projection[1][1]);
    const auto screen = projected.screen_position();
    const double original_x = screen.x * (.75 * width / height), original_y = screen.y * .75;
    sun.radius_squared = std::min(1.0, original_x * original_x + original_y * original_y);
    return sun;
}

float SunFlareOptics::exposure(const Projection& sun, const DazzleProbes& probes) {
    if (!count_) return 0;
    unsigned visible_samples = 0;
    for (std::size_t i = 0; i < 9; ++i) visible_samples += probes.visible(sun.first_probe + i);
    // G 1003cef1–1003cf6e, 1003d0bf: average the visible count including
    // initial zeroes, then divide by all nine probes, not the on-screen count.
    sum_ -= history_[oldest_];
    sum_ += visible_samples;
    history_[oldest_] = static_cast<unsigned char>(visible_samples);
    if (++oldest_ == history_.size()) oldest_ = 0;
    return (float(sum_) / float(history_.size())) / 9;
}

render::DrawItem SunFlareOptics::sprite(const Projection& sun, unsigned index, float exposure) const {
    const auto& layer = layers_[index];
    float size = layer.size;
    // G 1003d3e1–1003d438: white-out enlarges image one only. The input
    // is squared screen radius, with no square root and a strict threshold.
    if (index == 1 && sun.radius_squared < white_out_)
        size = float(size * (1 + (1 - sun.radius_squared / white_out_) * white_out_size_));
    const float extent = size * sun.half_extent;
    // G 1003d17e stores the two displaced eye coordinates before projection.
    const double scale = 1.0 - layer.location;
    const float x = float(sun.offset.x * scale), y = float(sun.offset.y * scale);
    render::DrawItem item;
    item.model[0] = glm::vec4(sun.basis[0] * extent, 0);
    item.model[1] = glm::vec4(sun.basis[1] * extent, 0);
    item.model[2] = glm::vec4(sun.basis[2], 0);
    item.model[3] = glm::vec4(sun.axis + (sun.basis[0] * x + sun.basis[1] * y), 1);
    item.sortDepth = sun.depth;
    // G 1003d220 restores the primary's unfiltered colour. The shader pair
    // (1003e37f–1003e453, 1003d9c4) is ONE + ONE, LEQUAL then ALWAYS.
    auto& material = item.material;
    material.color = glm::vec4(index ? layer.gradient * exposure : layer.gradient, 1);
    material.blend = render::BlendMode::Sum;
    material.cull = render::CullMode::None;
    material.depthTest = index == 0;
    material.depthWrite = false;
    material.lit = false;
    material.fog = render::FogMode::None;
    material.anisotropic = false;
    return item;
}

void SunFlare::load(const CourseSource& source, CourseScene& scene) {
    const auto& light = block(source.level, "Light_Class");
    optics_.read(light);
    if (!active()) return;
    if (scene.enable_texturing) {
        for (unsigned i = 0; i < optics_.count(); ++i) {
            const auto name = text(light, "sun_flare_texture_name_" + std::to_string(i), "");
            // G 1003dedd–1003e313: an empty name binds no texture; named slots
            // use the automatic format at the source extent, without mipmaps.
            textures_[i] = name.empty() ? 0 : source.textures.texture(name, "not_defined", {}, false);
        }
    } else {
        // Original resource suppression returns null without resolving the files.
        std::fill_n(textures_.begin(), optics_.count(), 0);
    }
    if (quad_) return;
    std::array<render::Vertex, 4> vertices;
    for (unsigned i = 0; i < vertices.size(); ++i) {
        const float u = float(i & 1), v = float(i >> 1);
        vertices[i].uv0 = {u, v};
        vertices[i].position = {2 * u - 1, 2 * v - 1, 0};
    }
    quad_ = source.renderer.createMesh({.vertices = vertices, .indices = {},
                                        .topology = render::PrimitiveTopology::TriangleStrip,
                                        .debugName = "Sun flare"});
    if (!quad_) throw std::runtime_error("Cannot upload sun flare geometry");
}

SunFlareOptics::Projection SunFlare::project(const CourseScene& scene, int width, int height, float visibility_width,
                                            DazzleProbes& probes) const {
    return optics_.project(scene.lighting, width, height, visibility_width, probes);
}

unsigned SunFlare::draw(render::IRenderer& renderer, const CourseScene&, const SunFlareOptics::Projection& sun,
                        const DazzleProbes& probes) {
    const float exposure = optics_.exposure(sun, probes);
    if (!exposure || !sun.depth) return 0;
    unsigned submitted = 0;
    for (unsigned i = 0; i < optics_.count(); ++i) {
        auto item = optics_.sprite(sun, i, exposure);
        if (item.model[0] == glm::vec4(0)) continue;
        item.mesh = quad_;
        item.material.baseTexture = textures_[i];
        renderer.draw(item);
        ++submitted;
    }
    return submitted;
}
} // namespace boarder
