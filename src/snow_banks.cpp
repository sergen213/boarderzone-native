#include "world.hpp"
#include "snow_crust.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace boarder {
namespace {
// Wind-space adaptation of dxu/wobble-fx snow/docs/snow/drifts.mjs (MIT).
// Wrap each octave, not just the final height. This gives the two sides of
// a tile the same slope even where the wind has curled a ledge back on itself.
constexpr float extent = 25.6f;
constexpr int size = snow_crust_size;

float wave(glm::vec2 uv, int across, int along, unsigned salt) {
    constexpr float d = .70710678f;
    constexpr std::array<glm::vec2, 8> directions{{{1,0}, {d,d}, {0,1}, {-d,d}, {-1,0}, {-d,-d}, {0,-1}, {d,-d}}};
    const glm::vec2 p = uv * glm::vec2(across, along);
    const glm::vec2 base = glm::floor(p), f = p - base;
    const auto corner = [&](int x, int z) {
        const auto a = unsigned((int(base.x) + x + across) % across);
        const auto b = unsigned((int(base.y) + z + along) % along);
        unsigned h = (a * 0x9e3779b1u) ^ (b * 0x85ebca77u) ^ salt;
        h = (h ^ (h >> 16)) * 0x7feb352du;
        return glm::dot(directions[h >> 29], f - glm::vec2(x, z));
    };
    const auto blend = f * f * f * (f * (f * 6.f - 15.f) + 10.f);
    return glm::mix(glm::mix(corner(0,0), corner(1,0), blend.x),
                    glm::mix(corner(0,1), corner(1,1), blend.x), blend.y);
}

float leaning(glm::vec2 p, int x, int z, unsigned seed) {
    const auto layered = [&](glm::vec2 q) {
        return wave(q, x, z, seed) + .5f * wave(q, 2*x, 2*z, seed + 71);
    };
    return layered(p - glm::vec2(.55f * layered(p) / x, 0));
}

float drift_height(glm::vec2 p) {
    const float worn = glm::smoothstep(-.22f, .32f, wave(p, 5, 5, 31));
    const float rise = .62f * leaning(p, 3, 4, 157) + .17f * leaning(p, 8, 11, 251) * (.4f + .6f * worn);
    const auto bend = glm::vec2(wave(p, 15, 15, 1), wave(p, 15, 15, 61));
    const float layer = rise * 5 + 2 * wave(p + bend * glm::vec2(.12f, .036f), 7, 24, 187) + .30f * wave(p, 23, 67, 167);
    const float f = layer - std::floor(layer);
    const float ledge = glm::smoothstep(.62f, 1.f, f) - glm::smoothstep(0.f, .68f, f);
    return rise + .060f * worn * ledge + .010f * leaning(p, 25, 34, 199);
}

std::vector<std::uint8_t> banks() {
    std::vector<float> heights(size * size);
    for (int z = 0; z < size; ++z)
        for (int x = 0; x < size; ++x)
            heights[z * size + x] = drift_height(glm::vec2(x, z) / float(size));
    const auto height = [&](int x, int z) { return heights[((z + size) % size) * size + (x + size) % size]; };
    const auto pack = [](float v) { return std::uint8_t(std::clamp(128.f + 127.f * v, 0.f, 255.f) + .5f); };
    std::vector<std::uint8_t> tile(size * size * 4);
    constexpr float slope = .5f * size / extent;
    for (int z = 0; z < size; ++z) {
        for (int x = 0; x < size; ++x) {
            auto* pixel = tile.data() + (z * size + x) * 4;
            pixel[0] = pack((height(x+1,z) - height(x-1,z)) * slope);
            pixel[1] = pack((height(x,z+1) - height(x,z-1)) * slope);
            pixel[2] = pack(height(x,z) * 1.6f);
            // A local hollow sees less of the sky. A second, wider stencil
            // distinguishes a trough from a constant steep planar slope.
            const float hollow = height(x+6,z) + height(x-6,z) + height(x,z+6) + height(x,z-6) - 4 * height(x,z);
            pixel[3] = std::uint8_t(255.f * std::clamp(1.f - 1.7f * hollow, .35f, 1.f));
        }
    }
    return tile;
}
} // namespace

void prepare_snow_surface(CourseScene& scene, render::IRenderer& renderer) {
    // Generate each map once per course, never during a draw. These are
    // linear data, independent of the original texture precision setting.
    const auto upload = [&](const char* label, std::span<const std::uint8_t> pixels) {
        render::TextureDesc texture;
        texture.width = texture.height = size;
        texture.pixels = pixels;
        texture.debugName = label;
        const auto handle = renderer.createTexture(texture);
        if (!handle) throw std::runtime_error("Cannot upload snow surface: " + texture.debugName);
        return handle;
    };
    scene.crystals = upload("Ice crystals", snow_crystals());
    scene.clods = upload("Powder clumps", snow_clods());
    scene.drifts = upload("Wind ledges", banks());
}
} // namespace boarder
