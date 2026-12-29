#include "course_view.hpp"
#include "snow.hpp"

#include <QTemporaryDir>
#include <array>
#include <cmath>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

class SnowPictures final : public render::IRenderer {
    [[noreturn]] static void unexpected() { throw std::runtime_error("Unexpected snowfall renderer call"); }
public:
    render::TextureHandle createTexture(const render::TextureDesc& desc) override {
        texture_name = desc.debugName;
        texel = {desc.pixels[0], desc.pixels[1], desc.pixels[2], desc.pixels[3]};
        generate_mips = desc.generateMips;
        texture_filter = desc.filter;
        return ++textures;
    }
    render::MeshHandle createMesh(const render::MeshDesc& desc) override {
        topology = desc.topology;
        mesh_indices.emplace_back(desc.indices.begin(), desc.indices.end());
        return mesh_indices.size();
    }
    void updateMesh(render::MeshHandle mesh, std::span<const render::Vertex> points,
                    std::span<const std::uint32_t> triangles) override {
        vertices.assign(points.begin(), points.end());
        if (!triangles.empty()) mesh_indices.at(mesh - 1).assign(triangles.begin(), triangles.end());
        updated = mesh;
        ++uploads;
    }
    void draw(const render::DrawItem& item) override {
        const auto& stored = mesh_indices.at(item.mesh - 1);
        require(item.firstIndex + item.indexCount <= stored.size(), "Snow drew past the stored triangles");
        const auto first = stored.begin() + item.firstIndex;
        indices.assign(first, first + item.indexCount);
        packet = item;
        ++draws;
    }
    void clear_frame() {
        vertices.clear();
        indices.clear();
        updated = 0;
        uploads = draws = 0;
    }
    void destroyMesh(render::MeshHandle) override {}
    void destroyTexture(render::TextureHandle) override {}
    bool deviceLost() const override { return false; }
    render::Backend backend() const override { unexpected(); }
    const render::Capabilities& capabilities() const override { unexpected(); }
    void updateTexture(render::TextureHandle, std::span<const std::uint8_t>) override { unexpected(); }
    bool beginFrame(const glm::vec4&) override { unexpected(); }
    void setViewport(const render::Rect&) override { unexpected(); }
    void setScene(const render::SceneParams&) override { unexpected(); }
    void setCanvas(glm::vec2, const render::Rect&) override { unexpected(); }
    void sprite(const render::Sprite&) override { unexpected(); }
    void endFrame(hr::render::FrameSync) override { unexpected(); }
    bool readback(std::vector<std::uint8_t>&, int&, int&) override { unexpected(); }
    void resize(int, int) override { unexpected(); }
    void setVsync(bool) override { unexpected(); }
    render::FrameStats stats() const override { unexpected(); }
    render::RendererProfile profile() const override { unexpected(); }

    render::MeshHandle updated = 0;
    std::vector<std::vector<std::uint32_t>> mesh_indices;
    render::TextureHandle textures = 0;
    render::PrimitiveTopology topology{};
    unsigned uploads = 0, draws = 0;
    render::DrawItem packet;
    std::vector<render::Vertex> vertices;
    std::vector<std::uint32_t> indices;
    std::string texture_name;
    std::array<std::uint8_t, 4> texel{};
    bool generate_mips = false;
    render::Filter texture_filter{};
};

void make_assets(const fs::path& root) {
    fs::create_directories(root / "testdata");
    constexpr std::array<std::uint8_t, 34> tga{
        0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 2, 0, 32, 0x28,
        0xb3, 0x2d, 0x1e, 0x72, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    std::ofstream file(root / "testdata/alpha.tga", std::ios::binary);
    file.exceptions(std::ios::badbit | std::ios::failbit);
    file.write(reinterpret_cast<const char*>(tga.data()), tga.size());
}

struct Fixture {
    explicit Fixture(const fs::path& root) : game(root) {
        scene.lighting.projection = projection(640, 480, original_vertical_fov);
    }

    void load(Snowfall& snow, std::string_view level, float amount = 1, int density = 0,
              std::optional<bool> illuminated = std::nullopt) {
        const CourseSource source{game, terrain, {}, {}, "day", parse_settings("Level_Data.txt", level), textures,
                                  pictures, ModelAxes(Settings{})};
        snow.load(source, scene, {.snowflake_amount = amount}, density, illuminated);
    }

    void paint(Snowfall& snow) {
        pictures.clear_frame();
        snow.draw(pictures, scene, {0}, 0);
    }

    Installation game;
    HeightField terrain{16, 16, 4, std::vector<float>(16 * 16)};
    SnowPictures pictures;
    TextureLibrary textures{game, pictures, {.depth = TextureDepth::high_color}};
    CourseScene scene;
};

struct VisibleFlake { glm::vec3 anchor; std::uint32_t color; };

void expect_frame(const Fixture& fixture, const Snowfall& snow, std::initializer_list<VisibleFlake> expected) {
    const auto& pictures = fixture.pictures;
    require(snow.visible() == expected.size(), "Snow's anchor frustum admitted the wrong number of flakes");
    if (!expected.size()) {
        require(!pictures.draws && !pictures.uploads, "Empty snowfall uploaded or drew the previous frame");
        return;
    }
    const auto& packet = pictures.packet;
    require(pictures.uploads == 1 && pictures.draws == 1 && packet.mesh == pictures.updated &&
            pictures.vertices.size() == expected.size() * 4 && pictures.indices.size() == expected.size() * 6 &&
            packet.indexCount == pictures.indices.size() && packet.firstIndex == 0 &&
            pictures.topology == render::PrimitiveTopology::Triangles,
            "Surviving flakes were not compacted into one indexed triangle draw");
    const auto& material = packet.material;
    require(material.depthTest && !material.depthWrite && !material.lit &&
            material.fog == render::FogMode::None && material.cull == render::CullMode::None &&
            material.blend == render::BlendMode::Sum && material.baseTexture,
            "Snow must sum textured vertex colors over active scene depth without writing depth");
    require(!pictures.generate_mips && pictures.texture_filter == render::Filter::Linear,
            "Flakes with texture_use_mipmap=0 must sample the base image without generating a mip chain");

    constexpr std::array<glm::vec2, 4> uv{{{0, 0}, {1, 0}, {0, 1}, {1, 1}}};
    constexpr std::array<unsigned, 6> corners{0, 1, 3, 3, 2, 0};
    const auto eye_from_mesh = fixture.scene.lighting.view * packet.model;
    unsigned flake = 0;
    for (const auto& visible : expected) {
        const auto anchor = glm::vec3(fixture.scene.lighting.view * glm::vec4(visible.anchor, 1));
        for (unsigned i = 0; i < uv.size(); ++i) {
            const auto& vertex = pictures.vertices[flake * 4 + i];
            const auto eye = glm::vec3(eye_from_mesh * glm::vec4(vertex.position, 1));
            require(eye == anchor + glm::vec3(.5f * uv[i], 0) && vertex.uv0 == uv[i],
                    "Flake anchoring, pool order, corner depth or UV changed");
            require(vertex.color == visible.color, "Snowflake lost opaque, nearest-even vertex color");
        }
        for (unsigned i = 0; i < corners.size(); ++i)
            require(pictures.indices[flake * 6 + i] == flake * 4 + corners[i],
                    "Flake triangles use the wrong UV diagonal or survivor base index");
        ++flake;
    }
}

void draw_geometry(const fs::path& root) {
    Fixture fixture(root);
    constexpr auto level = R"(Global_Snowing_Class {
        num_of_snowflakes=8; box_size={8,8,8}; speed=0; flake_scale=.5; texture_use_mipmap=0;
    };)";
    // Exact first-fill anchors of slots 0, 1 and 4 for the private MSVCRT stream.
    const glm::vec3 forward_anchor = glm::vec3(-10050, 2083, -16343) / 4096.f;
    const glm::vec3 back_anchor = glm::vec3(-660, 2785, 10116) / 4096.f;
    const glm::vec3 edge_anchor = glm::vec3(-6423, 443, 6897) / 4096.f;
    const glm::mat4 look_back{{-1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, -1, 0}, {0, 0, 0, 1}};
    auto& lighting = fixture.scene.lighting;
    lighting.sun.color = {.5f, .3f, .25f};
    lighting.ambient = {.125f, 0, 0};
    fixture.scene.lamps.push_back({{edge_anchor, {0, .2f, .25f}, 1}, .001f});
    fixture.scene.lamp_grid = LampGrid(std::array{LampGrid::Lamp{edge_anchor.x, edge_anchor.z, 1}});

    Snowfall unlit;
    fixture.load(unlit, level, 1, 0, false);
    constexpr std::uint32_t sun = 0xff404c80; // 127.5→128; binary32 76.5→76; 63.75→64.
    fixture.paint(unlit);
    // Slot 5's anchor is below the frustum, even though its square reaches inside.
    expect_frame(fixture, unlit, {{forward_anchor, sun}});

    const auto stock_projection = lighting.projection;
    lighting.projection = projection(640, 480, original_vertical_fov, 3);
    fixture.paint(unlit);
    expect_frame(fixture, unlit, {});
    lighting.projection = stock_projection;

    // The centered box does not move at the exact four-unit recenter threshold.
    // Slot 4 survives when it is the anchor, not the far right corner, being tested.
    lighting.view = look_back;
    fixture.paint(unlit);
    expect_frame(fixture, unlit, {{back_anchor, sun}, {edge_anchor, sun}});
    lighting.view = {{1, 0, 0, 0}, {0, 0, 1, 0}, {0, -1, 0, 0}, {0, 0, 0, 1}};
    fixture.paint(unlit);
    expect_frame(fixture, unlit, {});

    Snowfall lit;
    fixture.load(lit, level);
    lighting.view = look_back;
    fixture.paint(lit);
    // Only slot 4 is at the lamp; it adds green and blue after the ambient sum.
    expect_frame(fixture, lit, {{back_anchor, 0xff404c9f}, {edge_anchor, 0xff80809f}});
}

void authored_density(const fs::path& root) {
    Fixture fixture(root);
    Snowfall sparse;
    fixture.load(sparse, "Global_Snowing_Class {};", .25f);
    fixture.paint(sparse);
    const auto& pictures = fixture.pictures;
    require(sparse.count() == 400 && pictures.vertices.size() >= 4 && pictures.draws == 1,
            "Sparse snow class did not inherit the 1600-flake default before installed detail");
    require(pictures.texture_name == "testdata/alpha.tga" &&
            pictures.texel == std::array<std::uint8_t, 4>{0x11, 0x22, 0xbb, 0x77} &&
            pictures.packet.material.mipFilter == render::MipFilter::Linear,
            "Sparse snow class lost its texture, explicit RGBA4444 or mip default");
    const auto* quad = pictures.vertices.data();
    require(std::abs(quad[1].position.x - quad[0].position.x - .15f) < 1e-5f &&
            std::abs(quad[2].position.y - quad[0].position.y - .15f) < 1e-5f,
            "Sparse snow class lost the authored scale fallback");

    const auto count = [&](int authored, float amount, int density, unsigned expected) {
        const auto level = "Global_Snowing_Class { num_of_snowflakes=" + std::to_string(authored) +
                           (expected ? "; };" : "; texture_name=\"not-installed.tga\"; };");
        Snowfall snow;
        fixture.load(snow, level, amount, density);
        require(snow.count() == expected, "Flake density rounded, compounded, or revived disabled snow");
        if (!expected) {
            fixture.paint(snow);
            expect_frame(fixture, snow, {});
        }
    };
    count(10, .7f, 0, 6);
    count(10, .7f, 150, 15);
    count(1, .5f, 0, 0);
    count(10, 0, 0, 0);
    count(0, 1, 200, 0);

    Snowfall absent;
    fixture.load(absent, "", 1, 200);
    fixture.paint(absent);
    expect_frame(fixture, absent, {});
    require(absent.count() == 0 && !fixture.scene.warnings.empty(),
            "An absent snowfall class was treated as an authored sparse class");
}
} // namespace

int main() try {
    QTemporaryDir directory;
    require(directory.isValid(), "Cannot create snowfall fixture");
    const fs::path root(directory.path().toStdString());
    make_assets(root);
    draw_geometry(root);
    authored_density(root);
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
