#include "cloud_layer.hpp"

#include <cmath>
#include <glm/ext/matrix_transform.hpp>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace boarder {
namespace {
constexpr double turn = 2 * std::numbers::pi;

struct CloudStyle {
    glm::vec3 tint;
    float opacity, threshold;
};

CloudStyle cloud_style(std::string_view weather) {
    if (weather == "cloudy") return {{.72f, .76f, .83f}, .38f, .30f};
    if (weather == "sunset") return {{.98f, .62f, .50f}, .34f, .36f};
    if (weather == "night") return {{.27f, .32f, .51f}, .23f, .39f};
    return {{.90f, .93f, .98f}, .32f, .39f};
}

// Wrap the lattice, not the interpolated result. Each octave joins in both value and slope.
float noise(float u, float v, unsigned scale) {
    const unsigned columns = 16 * scale, rows = 6 * scale;
    const auto sample = [=](unsigned x, unsigned y) {
        std::uint32_t h = (x % columns) * 0x9e3779b1u ^ (y % rows) * 0x85ebca77u ^ scale;
        h = (h ^ (h >> 16)) * 0x7feb352du;
        h = (h ^ (h >> 15)) * 0x846ca68bu;
        return float(h >> 8) / 16777216.f;
    };
    u *= columns;
    v *= rows;
    const unsigned x = unsigned(u), y = unsigned(v);
    const float fx = glm::smoothstep(0.f, 1.f, u - x), fy = glm::smoothstep(0.f, 1.f, v - y);
    return std::lerp(std::lerp(sample(x, y), sample(x + 1, y), fx),
                     std::lerp(sample(x, y + 1), sample(x + 1, y + 1), fx), fy);
}

render::TextureHandle cloud_texture(render::IRenderer& renderer, float threshold) {
    constexpr unsigned width = 1024, height = 256;
    std::vector<std::uint8_t> pixels(width * height * 4);
    for (unsigned y = 0; y < height; ++y) {
        for (unsigned x = 0; x < width; ++x) {
            const float u = (x + .5f) / width, v = (y + .5f) / height;
            float density = 0;
            for (unsigned scale = 1; scale <= 16; scale *= 2)
                density += noise(u, v, scale) * (16.f / (31 * scale));
            const float alpha = glm::smoothstep(threshold, threshold + .30f, density);
            // Thin edges catch more light than the cores of the banks.
            const auto shade = std::uint8_t(255 - 68 * glm::smoothstep(.46f, .82f, density));
            auto* pixel = pixels.data() + (y * width + x) * 4;
            pixel[0] = pixel[1] = pixel[2] = shade;
            pixel[3] = std::uint8_t(255 * alpha);
        }
    }
    render::TextureDesc texture;
    texture.width = width;
    texture.height = height;
    texture.pixels = pixels;
    texture.debugName = "Cloud density";
    const auto handle = renderer.createTexture(texture);
    if (!handle) throw std::runtime_error("Cannot upload cloud density");
    return handle;
}
} // namespace

void CloudLayer::load(const CourseSource& source, const CourseScene& scene) {
    const auto style = cloud_style(source.weather);
    const auto tint = glm::mix(style.tint, glm::clamp(scene.lighting.ambient, 0.f, 1.f), .32f);
    const auto rgb = glm::uvec3(tint * 255.f);
    const auto color = rgb.r | (rgb.g << 8) | (rgb.b << 16);

    // The cloud shell is lit far from local lamps. Put it at far depth
    // independently of the gameplay clip so terrain still occludes it.
    constexpr unsigned segments = 128, bands = 16;
    std::vector<render::Vertex> vertices;
    std::vector<std::uint32_t> indices;
    vertices.reserve((segments + 1) * (bands + 1));
    indices.reserve(segments * bands * 6);
    for (unsigned row = 0; row <= bands; ++row) {
        const float t = float(row) / bands;
        const float elevation = glm::radians(64.f) * t;
        const float radius = std::cos(elevation), up = std::sin(elevation);
        const float fade = glm::smoothstep(0.f, .125f, t) * (1 - glm::smoothstep(.36f, 1.f, t));
        for (unsigned col = 0; col <= segments; ++col) {
            // Identical positions at the seam, but U reaches the next repeat.
            const float angle = float(turn) * (col % segments) / segments;
            auto& vertex = vertices.emplace_back();
            // Outward normals brighten the clouds looking towards the authored sun.
            vertex.normal = {radius * std::sin(angle), -up, radius * std::cos(angle)};
            vertex.position = 5950.f * vertex.normal;
            vertex.uv0 = {float(col) / segments, t * (1.6f - .6f * t)};
            vertex.color = color | (std::uint32_t(255 * fade) << 24);
            if (row == bands || col == segments) continue;
            const unsigned a = row * (segments + 1) + col, b = a + segments + 1;
            indices.insert(indices.end(), {a, a + 1, b, b, a + 1, b + 1});
        }
    }
    render::MeshDesc mesh;
    mesh.vertices = vertices;
    mesh.indices = indices;
    mesh.debugName = "Distant cloud banks";
    bank_.mesh = source.renderer.createMesh(mesh);
    if (!bank_.mesh) throw std::runtime_error("Cannot upload cloud banks");
    auto& material = bank_.material;
    material.baseTexture = cloud_texture(source.renderer, style.threshold);
    material.color.a = style.opacity;
    material.vertexColorLit = true;
    material.blend = render::BlendMode::AlphaBlend;
    material.depthWrite = false;
    material.fog = render::FogMode::None;
    material.atInfinity = true;
    bank_.sortDepth = std::numeric_limits<float>::infinity();
}

void CloudLayer::draw(render::IRenderer& renderer, const render::SceneParams& camera, double seconds, float wind) {
    if (!bank_.mesh) return;
    // Upper-air drift persists in calm conditions. Rotate the static shell rather
    // than updating UVs: streaming a mesh would flush queued transparency on GL.
    const float angle = float(std::remainder(seconds * (.0025 + wind * .0004), turn));
    const auto center = glm::translate(glm::mat4(1), camera.cameraPosition);
    bank_.model = glm::rotate(center, angle, glm::vec3(0, 1, 0));
    renderer.draw(bank_);
}
} // namespace boarder
