#include "ground_draw.hpp"
#include "ground_visibility.hpp"
#include "snow_interaction.hpp"
#include "world.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <compare>
#include <cstring>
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
// Keeps uploads and reports every drawn triangle with its paint pass.
class GroundPicture final : public GroundUploads {
public:
    using Corner = std::array<float, 3>;
    struct Triangle {
        bool additive;
        render::TextureHandle texture;
        std::array<Corner, 3> corners;
        std::array<std::uint32_t, 3> colors;
        auto operator<=>(const Triangle&) const = default;
    };

    render::MeshHandle createMesh(const render::MeshDesc& desc) override {
        meshes_.emplace_back();
        updateMesh(meshes_.size(), desc.vertices, desc.indices);
        return meshes_.size();
    }
    render::TextureHandle createTexture(const render::TextureDesc& desc) override {
        textures.push_back({desc.width, desc.height, {desc.pixels.begin(), desc.pixels.end()}});
        return textures.size() + 100;
    }
    struct Texture {
        unsigned width, height;
        std::vector<std::uint8_t> pixels;
    };
    std::vector<Texture> textures;
    std::vector<render::Material> drawn;
    void updateMesh(render::MeshHandle handle, std::span<const render::Vertex> vertices,
                    std::span<const std::uint32_t> indices) override {
        ++uploads;
        meshes_[handle - 1] = {{vertices.begin(), vertices.end()}, {indices.begin(), indices.end()}};
    }
    void draw(const render::DrawItem& draw) override {
        drawn.push_back(draw.material);
        const auto& [vertices, indices] = meshes_.at(draw.mesh - 1);
        for (auto i = draw.firstIndex; i < draw.firstIndex + draw.indexCount; i += 3) {
            Triangle triangle{draw.material.blend == render::BlendMode::Sum, draw.material.baseTexture, {}, {}};
            for (unsigned corner = 0; corner < 3; ++corner) {
                const auto& vertex = vertices.at(indices.at(i + corner));
                triangle.corners[corner] = {vertex.position.x, vertex.position.y, vertex.position.z};
                triangle.colors[corner] = vertex.color;
            }
            triangles.push_back(triangle);
        }
    }
    std::vector<Triangle> triangles;
    unsigned uploads = 0;

private:
    struct Mesh {
        std::vector<render::Vertex> vertices;
        std::vector<std::uint32_t> indices;
    };
    std::vector<Mesh> meshes_;
};

void retained_far_cells() {
    CourseScene scene;
    auto& surface = scene.ground_surface;
    surface.step = 2;
    surface.palette[0].texture = 1;
    surface.palette[1].texture = 2;
    for (unsigned level = 0; level < surface.levels.size(); ++level) {
        const unsigned columns = 104u >> level, rows = 160u >> level, stride = 2u << level;
        auto& lattice = surface.levels[level];
        lattice.columns = columns;
        lattice.rows = rows;
        for (unsigned z = 0; z <= rows; ++z) {
            for (unsigned x = 0; x <= columns; ++x) {
                const bool mixed = x * stride >= 64 && x * stride < 128;
                const MaterialBlend paint = mixed ? MaterialBlend{0, 1, 128, 127} : MaterialBlend{0, 0, 255, 0};
                lattice.points.push_back({0, {0, -1, 0}, 0xff000000u | x | z << 8, paint});
            }
        }
    }
    surface.seam_colors.assign(std::size_t(surface.levels[1].columns + 1) * (surface.levels[1].rows + 1),
                               0xffffffffu);
    // Nothing is clipped, so both paths must draw the same cells of the band.
    glm::mat4 clip(0);
    clip[3][3] = 1;
    constexpr glm::vec3 eye(100, -60, 16);

    GroundDraw regenerated, retained;
    retained.retain_far = true;
    GroundPicture expected, actual;
    unsigned previous_uploads = 0;
    std::vector<GroundPicture::Triangle> first;
    for (const float heading : {0.f, .4f, 0.f, -.9f, -.9f}) {
        glm::mat4 view(1);
        // Level camera looking along (sin, cos) of the heading; world Y is down.
        view[0][0] = std::cos(heading);
        view[2][0] = -std::sin(heading);
        view[0][2] = -std::sin(heading);
        view[2][2] = -std::cos(heading);
        view[1][1] = -1;
        const GroundVisibility visibility(400, {26, 40, 1}, eye, view, glm::mat4(1));
        expected.triangles.clear();
        actual.triangles.clear();
        previous_uploads = actual.uploads;
        regenerated.prepare(expected, scene, visibility, eye, clip);
        regenerated.submit(expected, scene, 0);
        retained.prepare(actual, scene, visibility, eye, clip);
        retained.submit(actual, scene, 0);
        std::ranges::sort(expected.triangles);
        std::ranges::sort(actual.triangles);
        check(expected.triangles.size() > 500, "The footprint did not reach the far band");
        check(actual.triangles == expected.triangles, "Retained far cells drew another picture than the strip writer");
        if (first.empty()) first = actual.triangles;
        else if (heading == 0.f)
            check(actual.triangles == first, "A view depended on the frames before it");
    }
    check(actual.uploads == previous_uploads, "An unchanged view uploaded the ground again");

    // Every band, retained or not, reads the same texel for the same world
    // sample, so no band or tile border can show a step in the light.
    check(std::ranges::none_of(actual.drawn, [](const auto& material) { return material.groundLight != 0; }),
          "Vertex-lit ground asked for a ground map");
    prepare_ground_maps(surface, actual);
    actual.drawn.clear();
    retained.submit(actual, scene, 0);
    const glm::vec2 size(surface.levels[0].columns + 1, surface.levels[0].rows + 1);
    check(!actual.drawn.empty() && std::ranges::all_of(actual.drawn, [&](const render::Material& material) {
        const auto map = material.groundMap;
        const glm::vec2 texel = glm::vec2(20, 12) * surface.step * glm::vec2(map.x, map.y) + glm::vec2(map.z, map.w);
        return material.groundLight == surface.light_map && material.groundNormal == surface.normal_map &&
               glm::length(texel * size - glm::vec2(20.5f, 12.5f)) < 1e-3f;
    }), "A band did not sample the ground maps at its own world position");
}

// The maps carry the near lattice's light unchanged and its spline normals;
// flat ground decodes to exactly straight up.
void ground_maps() {
    constexpr unsigned side = 33;
    const auto build = [](auto height) {
        HeightField grid{side, side, 2.f, {}};
        for (unsigned z = 0; z < side; ++z)
            for (unsigned x = 0; x < side; ++x) grid.heights.push_back(float(height(x * 2.0, z * 2.0)));
        GroundSurface surface;
        surface.step = 2;
        auto& lattice = surface.levels[0];
        lattice.columns = lattice.rows = side - 1;
        for (unsigned z = 0; z < side; ++z) {
            for (unsigned x = 0; x < side; ++x) {
                const auto point = surface_point(grid, x * 2.0, z * 2.0);
                lattice.points.push_back({float(point.height), glm::vec3(point.normal),
                                          0xff000000u | (x * 7) | (z * 5) << 8, {0, 0, 255, 0}});
            }
        }
        GroundPicture renderer;
        prepare_ground_maps(surface, renderer);
        check(renderer.textures.size() == 2 && surface.map_bytes > 2 * side * side * 4,
              "Ground maps or their mip levels were not accounted for");
        return std::pair(std::move(grid), std::move(renderer.textures));
    };
    const auto normal = [](const auto& map, unsigned x, unsigned z) {
        const auto* texel = &map.pixels[(z * map.width + x) * 4];
        const glm::vec2 n((texel[0] - 128.f) / 127.f, (texel[1] - 128.f) / 127.f);
        return glm::vec3(n.x, -std::sqrt(1.f - glm::dot(n, n)), n.y);
    };

    const auto flat = build([](double, double) { return 3.0; });
    for (unsigned z = 0; z < side; ++z) {
        for (unsigned x = 0; x < side; ++x) {
            check(normal(flat.second[1], x, z) == glm::vec3(0, -1, 0), "Flat ground does not decode straight up");
            std::uint32_t color;
            std::memcpy(&color, &flat.second[0].pixels[(z * side + x) * 4], 4);
            check(color == (0xff000000u | (x * 7) | (z * 5) << 8), "The light map changed the baked vertex light");
        }
    }

    // A plane has one analytic normal; a bowl's follows the spline's slope.
    const auto plane = build([](double x, double z) { return .3 * x - .2 * z; });
    const auto bowl = build([](double x, double z) { return .004 * ((x - 30) * (x - 30) + (z - 34) * (z - 34)); });
    const auto expected = glm::normalize(glm::vec3(.3f, -1.f, -.2f));
    for (unsigned z = 3; z < side - 3; ++z) {
        for (unsigned x = 3; x < side - 3; ++x) {
            check(glm::length(normal(plane.second[1], x, z) - expected) < .012f,
                  "The normal map differs from the plane's analytic normal");
            const double wx = x * 2.0, wz = z * 2.0, d = .01;
            const auto& grid = bowl.first;
            const glm::dvec3 slope((surface_height(grid, wx + d, wz) - surface_height(grid, wx - d, wz)) / (2 * d), -1,
                                   (surface_height(grid, wx, wz + d) - surface_height(grid, wx, wz - d)) / (2 * d));
            check(glm::length(normal(bowl.second[1], x, z) - glm::vec3(glm::normalize(slope))) < .02f,
                  "The normal map does not follow the spline surface");
        }
    }
}
} // namespace
int main() try {
    raw_row_budget();
    retained_far_cells();
    ground_maps();
    custom_rows();
    prepared_powder_contact();
    signed_powder_rise();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
