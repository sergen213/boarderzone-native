#include "lamp_halos.hpp"
#include "optics_capture.hpp"

#include <QTemporaryDir>
#include <algorithm>
#include <array>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;
using Texel = std::array<std::uint8_t, 4>;
constexpr Texel glow_texel{255, 0, 0, 34}, centre_texel{0, 255, 0, 17};

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void write_art(const fs::path& path, Texel top) {
    std::array<std::uint8_t, 34> tga{0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 2, 0, 32, 0x28};
    const Texel bottom{0, 0, 255, 68};
    for (unsigned i = 0; i < 4; ++i) {
        const auto& rgba = i < 2 ? top : bottom;
        const auto p = 18 + 4 * i;
        tga[p] = rgba[2];
        tga[p + 1] = rgba[1];
        tga[p + 2] = rgba[0];
        tga[p + 3] = rgba[3];
    }
    std::ofstream file(path, std::ios::binary);
    file.exceptions(std::ios::badbit | std::ios::failbit);
    file.write(reinterpret_cast<const char*>(tga.data()), tga.size());
}

struct Fixture {
    explicit Fixture(const fs::path& root) : game(root) {
        auto& camera = scene.lighting;
        camera.cameraPosition = {2, 1, 1};
        camera.view = {{0, 1, 0, 0}, {-1, 0, 0, 0}, {0, 0, 1, 0}, {1, -2, -1, 1}};
        // Positive X/Y perspective, near 1 and far 10.
        camera.projection = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, -11.f / 9, -1}, {0, 0, -20.f / 9, 0}};
        scene.occlusion.enabled = true;
        std::array<render::Vertex, 3> wall;
        wall[0].position = world({-.6f, -.6f, -2});
        wall[1].position = world({.6f, -.6f, -2});
        wall[2].position = world({0, .6f, -2});
        constexpr std::array<std::uint32_t, 3> triangle{0, 1, 2};
        scene.occlusion.mesh(blocker, wall, triangle, false);
    }

    glm::vec3 world(glm::vec3 eye) const {
        return scene.lighting.cameraPosition + glm::transpose(glm::mat3(scene.lighting.view)) * eye;
    }

    LampHalo& lamp(glm::vec3 eye) {
        auto& lamp = scene.lamps.emplace_back();
        lamp.light.position = world({8, 7, -5});
        lamp.light.color = {1, 0, 1};
        lamp.light.range = 20;
        lamp.intensity = 20;
        lamp.halo = {world(eye), {{2, 2}, .5f, 1}, {{1, 1}, .5f, 1}, 100, 121};
        return lamp.halo;
    }

    void load(const char* weather, bool carrier = true) {
        if (carrier) scene.lamp_carriers.push_back({{{1, 0, 0}, {3, 2, 2}}, 0, scene.lamps.size()});
        const CourseSource source{game, terrain, {}, {}, weather, parse_settings("Level_Data.txt", R"(
            Light_Class {
                dazzle_texture_name = "testdata/glow.tga";
                dazzle_texture_format = "4444";
                dazzle_centre_texture_name = "testdata/centre.tga";
                dazzle_centre_texture_format = "4444";
            }
        )"), textures, pictures, ModelAxes(Settings{})};
        halos.load(source, scene);
    }

    struct Pass { unsigned glows, centres; std::size_t probes; };
    Pass paint(bool with_wall = false, bool with_sun_probe = false) {
        pictures.draws.clear();
        scene.occlusion.begin(scene.lighting.cameraPosition, {0, 0, -1}, 1);
        if (with_wall) {
            render::DrawItem wall;
            wall.mesh = blocker;
            wall.material.cull = render::CullMode::None;
            scene.occlusion.submit(wall, world({0, 0, -2}), 1);
        }
        probes.begin(scene.lighting, {20, 30, 101, 81}, scene.occlusion);
        const auto glows = halos.draw_glows(pictures, scene, probes, 32);
        const auto lamp_probes = probes.size();
        if (with_sun_probe) probes.append(scene.lighting.projection * glm::vec4(-3, 0, -6, 1), .3f);
        const auto centres = halos.draw_centres(pictures, scene, probes);
        return {glows, centres, lamp_probes};
    }

    static constexpr render::MeshHandle blocker = 42;
    Installation game;
    HeightField terrain{16, 16, 4, std::vector<float>(16 * 16)};
    OpticsCapture pictures;
    TextureLibrary textures{game, pictures, {.depth = TextureDepth::high_color}};
    CourseScene scene;
    DazzleProbes probes;
    LampHalos halos;
};

void expect_sprite(const Fixture& fixture, unsigned i, glm::vec3 eye, glm::vec2 extent,
                   bool glow, bool textured = true) {
    const auto& packet = fixture.pictures.draws.at(i);
    const auto& material = packet.material;
    require(material.blend == render::BlendMode::Sum && material.depthTest == glow && !material.depthWrite &&
            !material.lit && material.cull == render::CullMode::None && material.fog == render::FogMode::None &&
            material.color == glm::vec4(1), "Lamp lost its ONE/ONE and unlit depth-state contract");
    require(packet.sortDepth == -eye.z, "Lamp's draw depth was biased as though it were a probe");
    if (textured) {
        const auto& texture = fixture.pictures.textures.at(material.baseTexture - 1);
        const auto& expected = glow ? glow_texel : centre_texel;
        require(texture.rgba.size() >= expected.size() &&
                std::equal(expected.begin(), expected.end(), texture.rgba.begin()),
                "The lamp drew the wrong layer texture or lost its nonopaque colour");
    } else {
        require(material.baseTexture == 0, "Disabling texturing did not bind a textureless lamp");
    }
    const auto eye_from_quad = fixture.scene.lighting.view * packet.model;
    unsigned corners = 0;
    for (const auto& vertex : fixture.pictures.meshes.at(packet.mesh - 1)) {
        const auto uv = vertex.uv0;
        const auto expected = glm::vec4(eye.x + (uv.x - .5f) * extent.x, eye.y + (uv.y - .5f) * extent.y, eye.z, 1);
        require(glm::length(eye_from_quad * glm::vec4(vertex.position, 1) - expected) < 1.e-5f &&
                vertex.color == 0xffffffffu,
                "Lamp corner lost its sign, bottom-up V, bulb offset, real depth or white vertex colour");
        require((uv.x == 0 || uv.x == 1) && (uv.y == 0 || uv.y == 1), "Lamp did not span the authored texture");
        corners |= 1u << (unsigned(uv.x) + 2 * unsigned(uv.y));
    }
    require(corners == 15, "Lamp did not draw all four textured corners");
}

void layers(const fs::path& root) {
    Fixture fixture(root);
    constexpr glm::vec3 near{0, 0, -4}, far{1.5f, 0, -6};
    auto& first = fixture.lamp(near);
    first.glow = {{-3, 2}, .25f, 2};
    first.centre = {{.5f, -1.5f}, .25f, 2};
    first.fade_start_squared = 16;
    first.fade_end_squared = 20;
    fixture.lamp(far);
    fixture.load("day");

    auto pass = fixture.paint(false, true);
    require(pass.glows == 2 && pass.centres == 2 && pass.probes == 2, "Day lamps lost a draw or a centre probe");
    // Distance squared is 17, including W; fade changes the centre cone response to 1/9.
    expect_sprite(fixture, 0, near, {-4.f / 3, 8.f / 9}, true);
    expect_sprite(fixture, 1, far, {2, 2}, true);
    expect_sprite(fixture, 2, near, {1.f / 18, -1.f / 6}, false);
    expect_sprite(fixture, 3, far, {1, 1}, false);

    pass = fixture.paint(true);
    require(pass.glows == 2 && pass.centres == 1, "A solid over one probe changed the glow or the other bulb");
    expect_sprite(fixture, 2, far, {1, 1}, false);

    fixture.scene.lamps[0].halo.centre.scale.y = 0;
    pass = fixture.paint(true);
    require(pass.glows == 2 && pass.centres == 1 && pass.probes == 2,
            "A degenerate centre must keep its probe row but submit no geometry");
    expect_sprite(fixture, 2, far, {1, 1}, false);
}

void clip_edge(const fs::path& root) {
    Fixture fixture(root);
    constexpr glm::vec3 edge{4, 0, -4};
    fixture.lamp(edge);
    fixture.load("night");
    const auto pass = fixture.paint();
    require(pass.glows == 1 && pass.centres == 0 && pass.probes == 1,
            "A bulb on a strict clip plane did not retain just the glow");
    const auto& draw = fixture.pictures.draws.at(0);
    const auto to_clip = fixture.scene.lighting.projection * fixture.scene.lighting.view * draw.model;
    bool inside = false, outside = false;
    for (const auto& vertex : fixture.pictures.meshes.at(draw.mesh - 1)) {
        const auto clip = to_clip * glm::vec4(vertex.position, 1);
        inside |= clip.x < clip.w;
        outside |= clip.x > clip.w;
    }
    require(inside && outside, "The submitted glow did not straddle the bulb's clip plane");
}

void switches_and_fence(const fs::path& root) {
    Fixture fixture(root);
    constexpr glm::vec3 eye{0, 0, -4};
    fixture.lamp(eye);
    fixture.scene.enable_texturing = false;
    fixture.load("night");
    auto pass = fixture.paint();
    require(pass.glows == 1 && pass.centres == 1, "Disabling texturing suppressed the halo instead of its texture");
    expect_sprite(fixture, 0, eye, {2, 2}, true, false);
    expect_sprite(fixture, 1, eye, {1, 1}, false, false);

    fixture.scene.lamps_enabled = false;
    pass = fixture.paint();
    require(pass.glows == 0 && pass.centres == 0 && fixture.pictures.draws.empty(),
            "Disabling lamps reused an earlier centre draw");

    Fixture fence(root);
    fence.lamp(eye);
    fence.load("night", false);
    pass = fence.paint();
    require(fence.scene.active_lamps().size() == 1 && pass.glows == 0 && pass.centres == 0 && pass.probes == 0 &&
            fence.pictures.draws.empty(), "A bound fence light without a visibility carrier drew a dazzle");
}
} // namespace

int main() {
    try {
        QTemporaryDir directory;
        require(directory.isValid(), "Cannot create lamp asset fixture");
        const fs::path root = directory.path().toStdString();
        fs::create_directory(root / "testdata");
        write_art(root / "testdata/glow.tga", glow_texel);
        write_art(root / "testdata/centre.tga", centre_texel);
        layers(root);
        clip_edge(root);
        switches_and_fence(root);
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
