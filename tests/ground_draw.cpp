#include "ground_draw.hpp"
#include "ground_visibility.hpp"
#include "snow_interaction.hpp"
#include "world.hpp"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

class GroundUploads : public render::IRenderer {
    [[noreturn]] static void unexpected() { throw std::runtime_error("Ground prepare used a non-mesh renderer operation"); }
public:
    render::MeshHandle createMesh(const render::MeshDesc&) override { return ++last_; }
    void updateMesh(render::MeshHandle, std::span<const render::Vertex>, std::span<const std::uint32_t>) override {}
    render::Backend backend() const override { unexpected(); }
    const render::Capabilities& capabilities() const override { unexpected(); }
    render::TextureHandle createTexture(const render::TextureDesc&) override { unexpected(); }
    void updateTexture(render::TextureHandle, std::span<const std::uint8_t>) override { unexpected(); }
    void destroyTexture(render::TextureHandle) override { unexpected(); }
    void destroyMesh(render::MeshHandle) override { unexpected(); }
    bool beginFrame(const glm::vec4&) override { unexpected(); }
    void setViewport(const render::Rect&) override { unexpected(); }
    void setScene(const render::SceneParams&) override { unexpected(); }
    void draw(const render::DrawItem& draw) override { materials.push_back(draw.material); }
    void setCanvas(glm::vec2, const render::Rect&) override { unexpected(); }
    void sprite(const render::Sprite&) override { unexpected(); }
    void endFrame(render::FrameSync) override { unexpected(); }
    bool readback(std::vector<std::uint8_t>&, int&, int&) override { unexpected(); }
    void resize(int, int) override { unexpected(); }
    void setVsync(bool) override { unexpected(); }
    render::FrameStats stats() const override { unexpected(); }
    render::RendererProfile profile() const override { unexpected(); }
    bool deviceLost() const override { unexpected(); }

    std::vector<render::Material> materials;

private:
    render::MeshHandle last_ = 0;
};
class SnowFieldUploads final : public GroundUploads {
public:
    render::TextureHandle createTexture(const render::TextureDesc&) override { return 1; }
};
void raw_row_budget() {
    GroundSurface surface{};
    surface.levels[0].columns = 8;
    surface.levels[0].rows = 10;
    const GroundBand band{0, {{0, -776, 16}, {8, -784, 16}, {-8, 0, 16}, {16, 0, 16}}};
    const glm::mat4 clip(1);
    const auto first = clip_ground_slab(surface, band, 0, {}, clip);
    check(first && first->left == 0 && first->right == 8 && first->top == 0 && first->bottom == 4,
          "A valid raw span did not retain the clipped right endpoint sample");
    check(!clip_ground_slab(surface, band, 1, {}, clip), "Intersecting the map revived a 401-sample raw span");
    check(!clip_ground_slab(surface, band, 2, {}, clip), "An edge sample alone became a slab outside the map");
    const auto final = clip_ground_slab(surface, band, 3, {}, clip);
    check(final && final->top == 8 && final->bottom == 10, "The final slab extended beyond the authored samples");
}

void custom_rows() {
    GroundSurface surface{};
    surface.step = 2.5f;
    const GroundPoint snow{0, {0, -1, 0}, 0xffffffffu, {0, 0, 255, 0}};
    surface.levels[0] = {8, 8, std::vector<GroundPoint>(81, snow), {}};
    const GroundBand band{0, {{0, 0, 8}, {8, 0, 8}}};
    glm::mat4 clip(1);
    clip[0][0] = clip[1][1] = clip[2][2] = .01f;
    GroundGeometry geometry;
    const auto slab_area = [&](unsigned row) {
        const auto slab = clip_ground_slab(surface, band, row, {5, -20, 4}, clip);
        check(slab.has_value(), "A fractional terrain slab lost its cells");
        const auto before = geometry.indices[0].size();
        append_ground_runs(geometry, *slab);
        const auto& indices = geometry.indices[0];
        float twice_area = 0;
        for (std::size_t i = before; i < indices.size(); i += 3) {
            const auto point = [&](std::size_t at) { return geometry.vertices[indices[at]].position; };
            const auto a = point(i), b = point(i + 1) - a, c = point(i + 2) - a;
            twice_area += std::abs(b.x * c.z - b.z * c.x);
        }
        return twice_area * .5f;
    };
    check(slab_area(0) == 100.f && slab_area(1) == 75.f,
          "Adjacent 8-unit scans overlapped or dropped cells on a 2.5-unit lattice");
    const GroundBand wide{0, {{0, -992, 8}}};
    check(!clip_ground_slab(surface, wide, 0, {}, clip), "Fractional raw width bypassed the sample limit");
}

void prepared_powder_contact() {
    GroundDraw ground;
    GroundUploads renderer;
    CourseScene scene;
    auto& surface = scene.ground_surface;
    surface.step = 2.5f;
    surface.palette[0].powder = 1.f;
    surface.palette[1].texture = 2;
    surface.levels[0] = {16, 16, std::vector<GroundPoint>(17 * 17, {0, {0, -1, 0}, 0xffffffffu, {0, 0, 255, 0}}), {}};
    for (unsigned z = 0; z < 17; ++z) {
        for (unsigned x = 7; x < 17; ++x) surface.levels[0].points[z * 17 + x].paint = {0, 1, 48, 207};
    }
    scene.snow_field = 1;
    scene.snow_bounds = {13, 13, 18, 18};
    scene.lighting.snowWindow = {8, 8, 1.f / 16.f, .2f};
    constexpr glm::vec3 eye(16, -20, 16);
    constexpr glm::vec2 snow(14.f, 15.5f), mixed(18.75f, 15.5f);
    glm::mat4 view(1), clip(1);
    view[1][1] = view[2][2] = -1;
    clip[0][0] = clip[1][1] = clip[2][2] = .01f;
    const GroundVisibility full(64, {}, eye, view, glm::mat4(1));
    const GroundVisibility reordered(64, {26, 34, 1}, eye, view, glm::mat4(1));

    check(ground.powder_weight(snow) == 0, "Contact existed before ground preparation");
    ground.prepare(renderer, scene, full, eye, clip);
    check(ground.powder_weight(snow) == 1 && ground.powder_weight({12.5f, snow.y}) == 0,
          "Visible snow did not report full interior and pinned edge weights");
    const auto partial_snow = [&] { return std::abs(ground.powder_weight(mixed) - 48.f / 255.f) < 1e-6f; };
    check(partial_snow(), "The hard overlay prevented the underlying snow from moving in proportion to its paint");
    ground.submit(renderer, scene, 0);
    const auto matching_surface = [&](const render::Material& material) {
        return material.baseTexture == 2 && material.snowField == scene.snow_field && material.snowPowder == 0;
    };
    check(std::ranges::any_of(renderer.materials, matching_surface),
          "The hard overlay did not share the displaced snow geometry with its original shading");
    check(ground.powder_weight({11.25f, snow.y}) == 0, "An unrefined near surface reported powder contact");

    surface.palette[1].powder = 1.f;
    ground.prepare(renderer, scene, reordered, eye, clip);
    check(ground.powder_weight(snow) == 1 && ground.powder_weight(mixed) == 1,
          "Reordering bands lost the visible powder strip or its newly eligible paint");
    surface.palette[1].void_surface = true;
    ground.prepare(renderer, scene, reordered, eye, clip);
    check(ground.powder_weight(snow) == 1 && partial_snow(),
          "Void paint contributed to the snow coverage or stopped the remaining snow from moving");

    glm::mat4 vertical(1);
    vertical[1][1] = vertical[2][2] = 0;
    vertical[1][2] = -1;
    vertical[2][1] = 1;
    ground.prepare(renderer, scene, GroundVisibility(64, {26, 34, 1}, eye, vertical, glm::mat4(1)), eye, clip);
    check(ground.powder_weight(snow) == 0, "An absent near band exposed a retained upload");
    ground.prepare(renderer, scene, reordered, eye, clip);
    check(ground.powder_weight(snow) == 1, "The returning near band did not restore its contact");
    scene.snow_field = 0;
    ground.prepare(renderer, scene, reordered, eye, clip);
    check(ground.powder_weight(snow) == 0, "Disabling Wobble reused the previous patch's contact");
}
void signed_powder_rise() {
    SnowInteraction interaction;
    CourseScene scene{};
    SnowFieldUploads renderer;
    constexpr int side = PowderField::size, middle = side / 2;
    constexpr float spacing = PowderField::extent / side;
    const glm::vec2 center(18.f, -8.f), low = center - PowderField::extent * .5f;
    const auto texel = [&](int x, int z) { return low + (glm::vec2(x, z) + .5f) * spacing; };
    const auto close = [](float a, float b) { return std::abs(a - b) < 1e-6f; };

    interaction.prepare(scene, renderer, center, 100, 0, 0, [&](PowderField& field) {
        field.press({texel(0, middle), texel(210, middle), .16f, 1.f, 0.f, 1.f, 100});
    });
    const auto bed = texel(middle, middle);
    check(close(interaction.rise(bed), -.20f) && interaction.settle(bed) == .065f,
          "A fully pressed texel did not retain the signed bed and the capped deck settle");
    const glm::vec2 faded(low.x + PowderField::extent * .09f, bed.y);
    check(close(interaction.rise(faded), -.10f), "The midpoint of the shader border fade did not halve the bed depth");
    check(interaction.rise(texel(3, middle)) == 0 && interaction.rise(texel(-1, middle)) == 0,
          "A pressed bed displaced the terrain at or beyond the faded window edge");

    const auto pixels = interaction.pixels();
    const auto red = [&](int x, int z) { return int(pixels[(z * side + x) * 4]); };
    bool checked_ridge = false;
    for (int z = middle; z < middle + 16; ++z) {
        const int a = red(middle, z), b = red(middle + 1, z);
        const int c = red(middle, z + 1), d = red(middle + 1, z + 1);
        const float average = (a + b + c + d) * .25f;
        if (a <= 128 || average <= 128.f || average == float(a)) continue;
        const auto corner = texel(middle, z) + spacing * .5f;
        check(close(interaction.rise(corner), .20f * (average - 128.f) / 127.f),
              "The raised rim did not bilinearly sample the texel-centred bytes before decoding");
        checked_ridge = true;
        break;
    }
    check(checked_ridge, "The sweep did not expose a raised rim with a measurable interpolation");
    check(interaction.rise(texel(middle, middle + 32)) == 0, "Neutral snow did not decode to zero rise");
    interaction.prepare(scene, renderer, center, 101, 0, 0, [](PowderField&) {});
    check(interaction.rise(bed) == 0, "An inactive tile kept the previous bed displacement");
}
} // namespace
int main() try {
    raw_row_budget();
    custom_rows();
    prepared_powder_contact();
    signed_powder_rise();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
