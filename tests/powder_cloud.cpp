// Powder slices and the cloud's GPU presentation. Run under tests/mesa-display.sh.
#include "powder_cloud.hpp"
#include "powder_flow.hpp"
#include "world.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <map>
#include <span>
#include <stdexcept>
#include <vector>

#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>

#include "offscreen_renderer.hpp"

namespace {
using namespace boarder;
namespace render = hr::render;
constexpr glm::ivec3 dimensions(PowderFlow::width, PowderFlow::height, PowderFlow::depth);
constexpr glm::vec3 extent(PowderFlow::cell * PowderFlow::width, PowderFlow::cell * PowderFlow::height,
                           PowderFlow::cell * PowderFlow::depth);
constexpr glm::ivec3 desktop_dimensions(DesktopPowderFlow::width, DesktopPowderFlow::height, DesktopPowderFlow::depth);
constexpr glm::vec3 desktop_extent = glm::vec3(desktop_dimensions) * DesktopPowderFlow::cell;
constexpr glm::vec3 low(3.f, 6.f, 8.f);
constexpr float near_clip = .1f, epsilon = 1e-4f;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

render::SceneParams camera(glm::vec3 eye, glm::vec3 direction, float far_clip = 50.f) {
    render::SceneParams scene;
    scene.cameraPosition = eye;
    scene.view = glm::lookAtRH(eye, eye + direction, glm::vec3(0.f, -1.f, 0.f));
    scene.projection = glm::perspective(1.25f, 16.f / 9.f, near_clip, far_clip);
    return scene;
}

template<bool Desktop = false>
unsigned verify(const PowderCloudSlices& slices, glm::vec3 eye, glm::vec3 forward, float front, float back,
                float occupied_front, float occupied_back) {
    require(!slices.vertices.empty() && !slices.indices.empty(), "Visible powder volume has no sections");
    const auto depth = [&](const render::Vertex& vertex) { return glm::dot(vertex.position - eye, forward); };
    const float step = slices.vertices.front().uv1.y;
    constexpr float cell = Desktop ? DesktopPowderFlow::cell : PowderFlow::cell;
    constexpr auto volume_extent = Desktop ? desktop_extent : extent;
    int count = int(std::ceil((back - front) / (.7f * cell)));
    if constexpr (Desktop) count = std::min(count, 56);
    require(std::abs(step - (back - front) / float(count)) < epsilon, "Occupied bounds changed the whole-volume stride");
    unsigned largest = 0;
    std::size_t face = 0, first = 0;
    for (int i = count - 1; i >= 0; --i) {
        const float expected = front + (float(i) + .5f) * step;
        if (expected <= occupied_front || expected >= occupied_back) continue;
        auto last = first;
        while (last < slices.vertices.size() && std::abs(depth(slices.vertices[last]) - expected) < epsilon) {
            const auto& vertex = slices.vertices[last++];
            const glm::vec3 uvw(vertex.uv0, vertex.uv1.x);
            require(glm::all(glm::greaterThanEqual(uvw, glm::vec3(0.f))) && glm::all(glm::lessThanEqual(uvw, glm::vec3(1.f))),
                    "Powder texture coordinates leave the atlas volume");
            require(glm::length(vertex.position - (low + uvw * volume_extent)) < epsilon && vertex.color == 0xffffffffu,
                    "Atlas coordinate is not anchored to the world cell or the mesh tints the light");
            require(vertex.uv1.y == step && depth(vertex) > front && depth(vertex) < back,
                    "Section has inconsistent spacing or crosses a clip plane");
        }
        const auto n = unsigned(last - first);
        require(n >= 3 && n <= 6, "Powder polygon is degenerate or not sorted back-to-front");
        largest = std::max(largest, n);
        for (unsigned i = 2; i < n; ++i) {
            require(face + 3 <= slices.indices.size(), "Powder section is missing triangles");
            const auto a = slices.indices[face++], b = slices.indices[face++], c = slices.indices[face++];
            require(a >= first && a < last && b >= first && b < last && c >= first && c < last,
                    "Powder triangle connects different depth sections");
            const auto p = slices.vertices[a].position;
            const auto normal = glm::cross(slices.vertices[b].position - p, slices.vertices[c].position - p);
            require(glm::dot(normal, -forward) > 0.f, "Powder triangle overlaps itself or faces away from the eye");
        }
        first = last;
    }
    require(first == slices.vertices.size() && face == slices.indices.size(),
            "Powder rendered extra sections outside the occupied, visible depth");
    return largest;
}

template<bool Desktop = false>
unsigned verify(const PowderCloudSlices& slices, glm::vec3 eye, glm::vec3 forward, float front, float back) {
    return verify<Desktop>(slices, eye, forward, front, back, front, back);
}

void axial_and_clipped() {
    const glm::vec3 toward(0.f, 0.f, 1.f);
    const auto center = low + extent * .5f;
    PowderCloudSlices slices;
    const glm::vec3 eye(center.x, center.y, low.z - 4.f);
    slices.build(camera(eye, toward), low, glm::ivec3(0), dimensions);
    require(verify(slices, eye, toward, 4.f, 4.f + extent.z) == 4, "Axis-facing sections are not rectangles");

    // From inside, no section may be taken between the camera and its near plane.
    const glm::vec3 inside(center.x, center.y, low.z + 1.f);
    slices.build(camera(inside, toward), low, glm::ivec3(0), dimensions);
    verify(slices, inside, toward, near_clip, extent.z - 1.f);
    slices.build(camera(inside, toward, 1.f), low, glm::ivec3(0), dimensions);
    verify(slices, inside, toward, near_clip, 1.f);
    // A sub-step interval still needs a sample for the fragment's clipped ray.
    constexpr float short_far = near_clip + .3f * PowderFlow::cell;
    slices.build(camera(inside, toward, short_far), low, glm::ivec3(0), dimensions);
    verify(slices, inside, toward, near_clip, short_far);
    require(slices.vertices.size() == 4, "A sub-step visible depth is lost or integrated more than once");

    for (const auto hidden : {glm::vec3(center.x, center.y, low.z + extent.z - near_clip * .5f),
                              glm::vec3(center.x, center.y, low.z + extent.z + 1.f), eye + glm::vec3(50.f, 0.f, 0.f),
                              eye + glm::vec3(0.f, 50.f, 0.f), eye - glm::vec3(0.f, 0.f, 50.f)}) {
        slices.build(camera(hidden, toward), low, glm::ivec3(0), dimensions);
        require(slices.vertices.empty() && slices.indices.empty(), "A fully clipped powder volume still has a draw");
    }
}

void occupied_envelope() {
    constexpr glm::ivec3 begin(0, 8, 17), end(3, 13, 22);
    constexpr glm::vec3 toward(0.f, 0.f, 1.f);
    const glm::vec3 inside = low + glm::vec3(.2f, 1.f, 1.8f);
    const glm::vec3 eye(inside.x, inside.y, low.z - 4.f);
    PowderCloudSlices slices;

    constexpr float short_far = near_clip + .3f * PowderFlow::cell;
    slices.build(camera(inside, toward, short_far), low, begin, end);
    require(verify(slices, inside, toward, near_clip, short_far) == 4 && slices.vertices.size() == 4,
            "A frustum fully inside the occupied box misses its sample");

    slices.build(camera(eye, toward), low, begin, end);
    require(verify(slices, eye, toward, 4.f, 4.f + extent.z, 5.6f, 6.3f) == 4,
            "The occupied box did not clip the whole-volume lattice");
    for (const auto& vertex : slices.vertices) {
        const auto p = vertex.position - low;
        require((std::abs(p.x) < epsilon || std::abs(p.x - .4f) < epsilon) &&
                (std::abs(p.y - .7f) < epsilon || std::abs(p.y - 1.4f) < epsilon),
                "The one-cell halo was lost or crossed the clamped atlas boundary");
    }
    slices.build(camera(inside, toward), low, begin, end);
    verify(slices, inside, toward, near_clip, extent.z - 1.8f, near_clip, .5f);

    const auto side = camera(low + glm::vec3(5.5f, 1.f, 1.f), toward);
    slices.build(side, low, glm::ivec3(0), dimensions);
    require(!slices.indices.empty(), "The domain test requires some visible empty space");
    slices.build(side, low, begin, end);
    require(slices.vertices.empty() && slices.indices.empty(), "An offscreen occupied box still has a draw");
    slices.build(camera(eye, toward), low, begin, begin);
    require(slices.vertices.empty() && slices.indices.empty(), "Padding created a draw from an empty envelope");
}

void oblique() {
    const auto forward = glm::normalize(glm::vec3(1.f, -.7f, 1.f));
    const auto eye = low + extent * .5f - 6.f * forward;
    const float reach = glm::dot(glm::abs(forward), extent * .5f);
    PowderCloudSlices slices;
    slices.build(camera(eye, forward), low, glm::ivec3(0), dimensions);
    require(verify(slices, eye, forward, 6.f - reach, 6.f + reach) == 6,
            "Oblique camera cannot see the full hexagonal cross-section");
}

void desktop_edge_slices() {
    constexpr glm::vec3 toward(0.f, 0.f, 1.f);
    constexpr glm::ivec3 begin = desktop_dimensions - glm::ivec3(3, 3, 6);
    const glm::vec3 eye = low + glm::vec3(desktop_extent.x - .10f, desktop_extent.y - .10f, -4.f);
    const float back = 4.f + desktop_extent.z;
    PowderCloudSlices slices;
    slices.build(camera(eye, toward), low, glm::ivec3(0), desktop_dimensions, true);
    require(verify<true>(slices, eye, toward, 4.f, back) == 4 && slices.vertices.size() == 56 * 4,
            "The desktop volume exceeds its slice budget or has missing slices");

    slices.build(camera(eye, toward), low, begin, desktop_dimensions, true);
    const float front = 4.f + float(begin.z - 1) * DesktopPowderFlow::cell;
    require(verify<true>(slices, eye, toward, 4.f, back, front, back) == 4,
            "The desktop edge envelope shifted the slice lattice");
    const auto edge_low = glm::vec3(begin - 1) * DesktopPowderFlow::cell;
    for (const auto& vertex : slices.vertices) {
        const auto p = vertex.position - low;
        require((std::abs(p.x - edge_low.x) < epsilon || std::abs(p.x - desktop_extent.x) < epsilon) &&
                (std::abs(p.y - edge_low.y) < epsilon || std::abs(p.y - desktop_extent.y) < epsilon),
                "The desktop halo misses its cell edges or crosses the atlas boundary");
    }

    const glm::vec3 inside(eye.x, eye.y, low.z + desktop_extent.z - .20f);
    const float short_far = near_clip + .3f * DesktopPowderFlow::cell;
    slices.build(camera(inside, toward, short_far), low, begin, desktop_dimensions, true);
    require(verify<true>(slices, inside, toward, near_clip, short_far) == 4 && slices.vertices.size() == 4,
            "The desktop near/far clip planes lost a sub-step section");
}

// Passes textures and compute to the real renderer, and records the draws,
// meshes and the bytes each atlas copy brought into a texture.
class Recorder final : public render::IRenderer, public render::Compute {
    [[noreturn]] static void unexpected() { throw std::runtime_error("Unexpected powder renderer operation"); }

public:
    struct Upload {
        int width, height;
        std::vector<std::uint8_t> rgba;
        int copied_rows = 0; // Rows of the last copy since clear_copies().
    };
    std::map<render::TextureHandle, Upload> textures;
    std::vector<std::vector<render::Vertex>> meshes;
    std::vector<render::DrawItem> draws;
    unsigned dispatches = 0, buffers = 0;

    explicit Recorder(render::IRenderer& real) : real_(real), compute_(*real.compute()) {}
    void clear_copies() {
        for (auto& [handle, texture] : textures) texture.copied_rows = 0;
    }

    render::Compute* compute() override { return this; }
    render::TextureHandle createTexture(const render::TextureDesc& desc) override {
        const auto handle = real_.createTexture(desc);
        textures[handle] = {int(desc.width), int(desc.height), {desc.pixels.begin(), desc.pixels.end()}};
        return handle;
    }
    void destroyTexture(render::TextureHandle handle) override {
        real_.destroyTexture(handle);
        textures.erase(handle);
    }
    render::MeshHandle createMesh(const render::MeshDesc& desc) override {
        meshes.emplace_back(desc.vertices.begin(), desc.vertices.end());
        return render::MeshHandle(meshes.size());
    }
    void updateMesh(render::MeshHandle handle, std::span<const render::Vertex> vertices,
                    std::span<const std::uint32_t>) override {
        meshes.at(handle - 1).assign(vertices.begin(), vertices.end());
    }
    void draw(const render::DrawItem& item) override { draws.push_back(item); }

    render::BufferHandle createBuffer(const render::BufferDesc& desc) override {
        ++buffers;
        return compute_.createBuffer(desc);
    }
    void updateBuffer(render::BufferHandle h, std::size_t offset, std::span<const std::byte> bytes) override {
        compute_.updateBuffer(h, offset, bytes);
    }
    void destroyBuffer(render::BufferHandle h) override { compute_.destroyBuffer(h); }
    render::KernelHandle kernel(std::string_view name) override { return compute_.kernel(name); }
    void dispatch(render::KernelHandle kernel, std::span<const render::BufferHandle> buffers,
                  std::span<const render::TextureHandle> textures_, std::span<const std::byte> constants,
                  glm::uvec3 groups) override {
        ++dispatches;
        compute_.dispatch(kernel, buffers, textures_, constants, groups);
    }
    void barrier() override { compute_.barrier(); }
    void copyToTexture(render::BufferHandle from, std::size_t offset, render::TextureHandle to,
                       std::uint32_t first, std::uint32_t count) override {
        compute_.copyToTexture(from, offset, to, first, count);
        auto& upload = textures.at(to);
        const auto stride = 4 * std::size_t(upload.width);
        require(count && first + count <= unsigned(upload.height) && offset == first * stride,
                "An atlas copy leaves the texture");
        std::vector<std::uint8_t> atlas(stride * upload.height);
        require(compute_.readBuffer(from, 0, std::as_writable_bytes(std::span(atlas))), "Cannot read the atlas back");
        std::copy_n(atlas.begin() + offset, count * stride, upload.rgba.begin() + offset);
        require(upload.rgba == atlas, "A partial copy left stale texels outside the copied rows");
        upload.copied_rows = int(count);
    }
    bool readBuffer(render::BufferHandle h, std::size_t offset, std::span<std::byte> out) override {
        return compute_.readBuffer(h, offset, out);
    }

    render::Backend backend() const override { unexpected(); }
    const render::Capabilities& capabilities() const override { unexpected(); }
    void updateTexture(render::TextureHandle, std::span<const std::uint8_t>) override { unexpected(); }
    void destroyMesh(render::MeshHandle) override { unexpected(); }
    bool beginFrame(const glm::vec4&) override { unexpected(); }
    void setViewport(const render::Rect&) override { unexpected(); }
    void setScene(const render::SceneParams&) override { unexpected(); }
    void setCanvas(glm::vec2, const render::Rect&) override { unexpected(); }
    void sprite(const render::Sprite&) override { unexpected(); }
    void endFrame(render::FrameSync) override { unexpected(); }
    bool readback(std::vector<std::uint8_t>&, int&, int&) override { unexpected(); }
    void resize(int, int) override { unexpected(); }
    void setVsync(bool) override { unexpected(); }
    render::FrameStats stats() const override { unexpected(); }
    render::RendererProfile profile() const override { unexpected(); }
    bool deviceLost() const override { unexpected(); }

private:
    render::IRenderer& real_;
    render::Compute& compute_;
};

constexpr int billow_size = 96, tile = billow_size + 2, columns = 12;

glm::vec3 scalar_feature(glm::ivec3 cell, int period) {
    glm::uvec3 seed = glm::uvec3(cell + glm::ivec3(period * 131, 17, 59));
    seed = seed * 1664525u + 1013904223u;
    const auto cross_mix = [](glm::uvec3 v) {
        return v + glm::uvec3(v.y * v.z, v.z * v.x, v.x * v.y);
    };
    seed = cross_mix(seed);
    seed = cross_mix(seed ^ (seed >> 16u));
    return glm::vec3(seed >> 8u) * (1.f / 16777216.f);
}

float scalar_billow(glm::ivec3 texel, int period) {
    const auto p = (glm::vec3(texel) + .5f) * (float(period) / billow_size);
    const auto base = glm::ivec3(p);
    const auto inside = p - glm::vec3(base);
    float nearest = 1.f;
    for (int z = -1; z <= 1; ++z)
        for (int y = -1; y <= 1; ++y)
            for (int x = -1; x <= 1; ++x) {
                const glm::ivec3 offset(x, y, z);
                const auto cell = (base + offset + period) % period;
                const auto delta = glm::vec3(offset) + scalar_feature(cell, period) - inside;
                nearest = std::min(nearest, glm::dot(delta, delta));
            }
    return 1.f - std::sqrt(nearest);
}

void verify_billows(const Recorder::Upload& atlas) {
    require(atlas.width == columns * tile && atlas.height == billow_size / columns * tile &&
            atlas.rgba.size() == std::size_t(atlas.width) * atlas.height * 4,
            "Billow atlas has the wrong tiled dimensions");
    const auto pixel = [&](int x, int y, int z) {
        const auto column = (z % columns) * tile + x + 1;
        const auto row = (z / columns) * tile + y + 1;
        return atlas.rgba.data() + 4 * (row * atlas.width + column);
    };
    // Check both sides of cell boundaries in all four octaves and at the
    // texture wrap. The scalar oracle hashes every neighbour independently.
    constexpr std::array samples{0, 1, 2, 3, 5, 6, 11, 12, 23, 24, 47, 48, 92, 93, 94, 95};
    for (const auto z : samples)
        for (const auto y : samples)
            for (const auto x : samples) {
                const glm::ivec3 texel(x, y, z);
                const auto a = scalar_billow(texel, 4), b = scalar_billow(texel, 8);
                const auto c = scalar_billow(texel, 16), d = scalar_billow(texel, 32);
                const std::array expected{
                    std::uint8_t((a * .55f + b * .28f + c * .17f) * 255.f + .5f),
                    std::uint8_t((b * .5f + c * .3f + d * .2f) * 255.f + .5f),
                    std::uint8_t(0), std::uint8_t(255),
                };
                require(std::equal(expected.begin(), expected.end(), pixel(x, y, z)),
                        "Billow texel differs from scalar Worley noise");
            }
    const auto same = [](const auto* a, const auto* b) { return std::equal(a, a + 4, b); };
    for (int z = 0; z < billow_size; ++z) {
        for (int y = 0; y < billow_size; ++y)
            require(same(pixel(-1, y, z), pixel(billow_size - 1, y, z)) &&
                    same(pixel(billow_size, y, z), pixel(0, y, z)),
                    "Billow columns do not wrap within their tile");
        for (int x = -1; x <= billow_size; ++x)
            require(same(pixel(x, -1, z), pixel(x, billow_size - 1, z)) &&
                    same(pixel(x, billow_size, z), pixel(x, 0, z)),
                    "Billow rows do not wrap within their tile");
    }
}

constexpr int volume_rows = PowderFlow::height * PowderFlow::depth;

struct PowderSheets {
    std::span<const std::uint8_t> density, stretch;
};

const Recorder::Upload& uploaded(const Recorder& renderer, render::TextureHandle handle) {
    const auto found = renderer.textures.find(handle);
    require(found != renderer.textures.end(), "Powder draw binds a missing texture");
    return found->second;
}

template<class Grid = PowderFlow>
PowderSheets powder_sheets(const Recorder& renderer, const render::Material& material) {
    constexpr int rows = Grid::height * Grid::depth;
    const auto& density = uploaded(renderer, material.baseTexture);
    const auto& stretch = uploaded(renderer, material.snowField);
    require(density.width == Grid::width && density.height == rows &&
            density.rgba.size() == std::size_t(Grid::width) * rows * 4,
            "Drawn powder density sheet has the wrong dimensions");
    require(stretch.width == 3 * Grid::width && stretch.height == rows &&
            stretch.rgba.size() == 3 * density.rgba.size(),
            "Drawn powder displacement sheet has the wrong dimensions");
    return {density.rgba, stretch.rgba};
}

auto stretch_at(std::span<const std::uint8_t> sheet, std::size_t cell) {
    constexpr auto width = PowderFlow::width;
    const auto first = 4 * (cell / width * (3 * width) + cell % width);
    const auto component = [&](unsigned panel, unsigned channel) {
        const auto i = first + 4 * width * panel + 2 * channel;
        return std::uint16_t(sheet[i] | (unsigned(sheet[i + 1]) << 8));
    };
    return std::array{std::array{component(0, 0), component(0, 1), component(1, 0)},
                      std::array{component(1, 1), component(2, 0), component(2, 1)}};
}

void verify_moving_powder(PowderSheets current, PowderSheets previous = {}) {
    constexpr std::array<std::uint16_t, 3> zero{32768, 32768, 32768};
    std::array<bool, 2> moving{};
    for (std::size_t cell = 0; cell < current.density.size() / 4; ++cell) {
        if (!current.density[4 * cell] || (!previous.density.empty() && !previous.density[4 * cell])) continue;
        const auto before = previous.stretch.empty() ? std::array{zero, zero} : stretch_at(previous.stretch, cell);
        const auto after = stretch_at(current.stretch, cell);
        for (unsigned copy = 0; copy < moving.size(); ++copy) moving[copy] |= after[copy] != before[copy];
        if (moving[0] && moving[1]) return;
    }
    require(false, "Both powder noise coordinates must move where the drawn density is occupied");
}

PowderContact landing_contact(std::size_t sample, unsigned landing) {
    if (sample < landing) return PowderContact{.velocity = {0.f, 7.f, 0.f}, .airborne = true};
    if (sample == landing) return PowderContact{.radius = .3f};
    return PowderContact{};
}

void upload_and_replay_visible_powder(render::IRenderer& real) {
    const PowderGround ground{nullptr, [](const void*, glm::vec2) { return 0.f; },
                              [](const void*, glm::vec2) { return .165f; }};
    Recorder renderer(real);
    PowderPlume plume(0.f, {0.f, -1.f, 0.f}, PowderPlume::Detail::background);
    PowderCloud cloud;
    CourseScene scene;
    scene.powder_shadows = true;
    const glm::vec3 forward(0.f, 0.f, 1.f);
    scene.lighting = camera({0.f, -1.f, -6.f}, forward);
    scene.lighting.sun.direction = {0.f, 1.f, 0.f};
    const auto powder_draw = [&] {
        return std::find_if(renderer.draws.begin(), renderer.draws.end(),
                            [](const auto& draw) { return draw.material.powderCloud; });
    };
    const auto powder_uploaded = [&] {
        return std::any_of(renderer.textures.begin(), renderer.textures.end(), [](const auto& entry) {
            const auto& upload = entry.second;
            return (upload.height == volume_rows &&
                    (upload.width == PowderFlow::width || upload.width == 3 * PowderFlow::width)) ||
                   (upload.width == columns * tile && upload.height == billow_size / columns * tile);
        });
    };
    const auto show = [&] {
        renderer.draws.clear();
        renderer.clear_copies();
        cloud.prepare(scene, renderer, PowderPlay::recorded);
        cloud.draw(renderer);
    };
    const auto material = [&] {
        const auto draw = powder_draw();
        require(cloud.active() && draw != renderer.draws.end() && draw->mesh && draw->indexCount,
                "A visible landing did not draw a powder cloud");
        return draw->material;
    };

    constexpr unsigned landing = 10, reveal = landing + 2, later = reveal + 5;
    const auto seek = [&](unsigned tick) {
        plume.seek(ground, tick, [](std::size_t sample) { return landing_contact(sample, landing); });
        show();
    };
    show();
    require(!cloud.active() && powder_draw() == renderer.draws.end() && !powder_uploaded(),
            "An unattached cloud presented powder");
    cloud.load(plume, 0.f, false, renderer);
    require(powder_uploaded(), "Loading left the volume's textures for the first landing to create");
    const auto idle = [&] {
        return !cloud.active() && powder_draw() == renderer.draws.end() && !renderer.dispatches &&
               std::ranges::all_of(renderer.textures, [](const auto& entry) { return !entry.second.copied_rows; });
    };
    seek(landing - 1);
    require(idle(), "Powder was solved or presented before the landing");

    const auto visible = scene.lighting;
    scene.lighting = camera({50.f, -1.f, -6.f}, forward);
    seek(reveal);
    require(idle(), "A clipped landing solved, uploaded or drew powder");

    scene.lighting = visible;
    seek(reveal);
    const auto first = material();
    require(first.snowClock == float(reveal - landing + 1),
            "The powder clock did not count from the clipped deposit");
    verify_billows(uploaded(renderer, first.secondTexture));
    const auto start = powder_sheets(renderer, first);
    verify_moving_powder(start);
    require(scene.powder_light == first.baseTexture, "The clipped plume lost its full-density shadow field");

    glm::ivec3 begin = dimensions, end(0);
    for (int z = 0; z < dimensions.z; ++z)
        for (int y = 0; y < dimensions.y; ++y)
            for (int x = 0; x < dimensions.x; ++x) {
                if (!start.density[4 * (x + dimensions.x * (y + dimensions.y * z))]) continue;
                const glm::ivec3 cell(x, y, z);
                begin = glm::min(begin, cell);
                end = glm::max(end, cell + 1);
            }
    const glm::vec3 origin(scene.lighting.powderOrigin);
    const auto& vertices = renderer.meshes.at(powder_draw()->mesh - 1);
    PowderCloudSlices whole;
    whole.build(scene.lighting, origin, glm::ivec3(0), dimensions);
    require(vertices.size() < whole.vertices.size(), "An isolated landing still drew the full volume");
    glm::vec3 mesh_low(1e9f), mesh_high(-1e9f);
    for (const auto& vertex : vertices) {
        mesh_low = glm::min(mesh_low, vertex.position);
        mesh_high = glm::max(mesh_high, vertex.position);
    }
    require(glm::all(glm::lessThanEqual(mesh_low, origin + glm::vec3(begin) * PowderFlow::cell + PowderFlow::cell)) &&
            glm::all(glm::greaterThanEqual(mesh_high, origin + glm::vec3(end) * PowderFlow::cell - PowderFlow::cell)),
            "The presented mesh cuts off visible density");
    const std::vector<std::uint8_t> first_density(start.density.begin(), start.density.end());
    const std::vector<std::uint8_t> first_stretch(start.stretch.begin(), start.stretch.end());
    const auto require_same = [&](const char* message) {
        const auto held = material();
        const auto sheets = powder_sheets(renderer, held);
        require(held.snowClock == first.snowClock && std::ranges::equal(sheets.density, first_density) &&
                std::ranges::equal(sheets.stretch, first_stretch), message);
    };

    const auto dispatched = renderer.dispatches;
    seek(reveal);
    require(renderer.dispatches == dispatched, "Holding a frame solved it again");
    require_same("Holding a powder frame changed its visible sheets or clock");

    seek(later);
    const auto advanced = material();
    require(advanced.snowClock == float(later - landing + 1), "The visible powder clock stopped after landing");
    verify_moving_powder(powder_sheets(renderer, advanced), {first_density, first_stretch});
    for (const auto handle : {advanced.baseTexture, advanced.snowField}) {
        const auto& sheet = uploaded(renderer, handle);
        require(sheet.copied_rows > 0 && sheet.copied_rows < sheet.height,
                "An isolated plume still transferred its entire atlas");
    }

    seek(landing - 1);
    require(!cloud.active() && powder_draw() == renderer.draws.end(), "Rewinding before landing still drew powder");
    seek(reveal);
    require_same("Replaying the same landing changed the visible powder");
}

void desktop_upload_and_shadows(render::IRenderer& real) {
    const PowderGround ground{nullptr, [](const void*, glm::vec2) { return 0.f; },
                              [](const void*, glm::vec2) { return .165f; }};
    Recorder renderer(real);
    PowderPlume plume(0.f, {0.f, -1.f, 0.f}, PowderPlume::Detail::background);
    PowderCloud cloud;
    CourseScene scene;
    scene.powder_shadows = false;
    const glm::vec3 forward(0.f, 0.f, 1.f);
    scene.lighting = camera({0.f, -1.f, -6.f}, forward);
    scene.lighting.sun.direction = {0.f, 1.f, 0.f};

    cloud.load(plume, 0.f, true, renderer);
    const auto loaded = renderer.textures.size();
    cloud.prepare(scene, renderer, PowderPlay::recorded);
    require(!cloud.active() && !renderer.dispatches && scene.lighting.powderOrigin.w == 0.f,
            "The empty desktop flow left a volume or shadow");
    plume.seek(ground, 12, [](std::size_t sample) { return landing_contact(sample, 10); });
    cloud.prepare(scene, renderer, PowderPlay::recorded);
    cloud.draw(renderer);
    require(cloud.active() && renderer.draws.size() == 1 && renderer.draws.front().material.powderCloud,
            "Desktop mode cannot draw the landing with shadows turned off");
    const auto material = renderer.draws.front().material;
    powder_sheets<DesktopPowderFlow>(renderer, material);
    require(renderer.textures.size() == loaded, "The first landing created textures");
    constexpr float scale = 1.f / DesktopPowderFlow::cell;
    require(!scene.powder_light && scene.lighting.powderOrigin.w == -scale,
            "Disabling desktop shadows also removed the cloud's sampling scale");

    scene.powder_shadows = true;
    cloud.prepare(scene, renderer, PowderPlay::recorded);
    require(cloud.active() && scene.powder_light == material.baseTexture && scene.lighting.powderOrigin.w == scale,
            "Desktop powder shadows did not use the displayed cloud's full density sheet");

    // Move the projected shadow across the atlas, then retract it. The
    // previous shadow must disappear even outside the newly lit rows.
    for (const float z : {-1.f, 1.f, 0.f}) {
        scene.lighting.sun.direction = {0.f, 1.f, z};
        renderer.clear_copies();
        cloud.prepare(scene, renderer, PowderPlay::recorded);
        require(scene.powder_light == material.baseTexture &&
                uploaded(renderer, material.baseTexture).copied_rows > 0 &&
                !uploaded(renderer, material.snowField).copied_rows,
                "Relighting failed to refresh the existing desktop shadow independently");
    }

    scene.lighting = camera({50.f, -1.f, -6.f}, forward);
    cloud.prepare(scene, renderer, PowderPlay::recorded);
    require(!cloud.active() && !scene.powder_light && scene.lighting.powderOrigin.w == 0.f,
            "The culled desktop volume left stale shadow data");
}

// The air moves on while the camera looks away, so looking back has nothing to
// catch up; only a long live frame is spread over the following ones.
void unseen_powder_keeps_moving(render::IRenderer& real) {
    const PowderGround ground{nullptr, [](const void*, glm::vec2) { return 0.f; },
                              [](const void*, glm::vec2) { return .165f; }};
    Recorder renderer(real);
    PowderPlume plume(0.f, {0.f, -1.f, 0.f}, PowderPlume::Detail::background);
    PowderCloud cloud;
    CourseScene scene;
    scene.powder_shadows = true;
    const glm::vec3 forward(0.f, 0.f, 1.f);
    const auto toward = camera({0.f, -1.f, -6.f}, forward), away = camera({50.f, -1.f, -6.f}, forward);
    cloud.load(plume, 0.f, false, renderer);
    const auto buffers = renderer.buffers;
    const auto meshes = renderer.meshes.size(), textures = renderer.textures.size();
    const auto frame = [&](unsigned tick, const render::SceneParams& view, PowderPlay play) {
        plume.seek(ground, tick, [](std::size_t sample) { return landing_contact(sample, 10); });
        scene.lighting = view;
        scene.lighting.sun.direction = {0.f, 1.f, 0.f};
        const auto before = cloud.steps();
        cloud.prepare(scene, renderer, play);
        return cloud.steps() - before;
    };

    frame(12, toward, PowderPlay::live);
    require(cloud.active(), "The landing did not show");
    std::uint64_t unseen = 0;
    for (unsigned tick = 14; tick <= 312; tick += 2) {
        const auto steps = frame(tick, away, PowderPlay::live);
        require(steps <= 1 && !cloud.active(), "Unseen powder ran more than its completed batch");
        unseen += steps;
    }
    require(unseen == 60, "Unseen powder did not advance once per batch");
    require(frame(314, toward, PowderPlay::live) <= 2 && cloud.active(), "Looking back caught up in one frame");
    require(frame(714, toward, PowderPlay::live) == 4, "A long live frame was not bounded to four batches");
    require(frame(716, toward, PowderPlay::recorded) == 77, "A recorded frame did not solve its exact tick");
    require(renderer.buffers == buffers && renderer.meshes.size() == meshes && renderer.textures.size() == textures,
            "A ride created GPU storage");
}
} // namespace

int main() {
    try {
        axial_and_clipped();
        occupied_envelope();
        oblique();
        desktop_edge_slices();
        for (const auto backend : {render::Backend::OpenGL, render::Backend::Vulkan}) {
            const auto renderer = offscreen_renderer(backend);
            if (!renderer) return 77;
            upload_and_replay_visible_powder(*renderer);
            desktop_upload_and_shadows(*renderer);
            unseen_powder_keeps_moving(*renderer);
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
