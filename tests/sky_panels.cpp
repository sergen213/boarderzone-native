#include "optics_capture.hpp"
#include "world.hpp"

#include <QTemporaryDir>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;

void require(bool valid, const char* message) {
    if (!valid) throw std::runtime_error(message);
}

void save(const fs::path& path, std::string_view bytes) {
    std::ofstream out(path, std::ios::binary);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out.write(bytes.data(), bytes.size());
}

std::string_view bytes(const auto& value) {
    return {reinterpret_cast<const char*>(&value), sizeof(value)};
}

void make_mesh(const fs::path& path) {
    constexpr std::array<surrender::Triangle, 2> faces{{{0, 1, 2}, {0, 2, 3}}};
    constexpr std::array<surrender::Position, 4> positions{{{1, 2, 3}, {2, 2, 3}, {1, 3, 3}, {1, 2, 4}}};
    constexpr std::array<surrender::FaceCoordinates, 2> uv{{{.25f, .125f, .75f, .125f, .25f, .625f},
                                                           {.5f, .25f, .75f, .5f, .5f, .75f}}};
    constexpr float transform[]{1, 0, 0, 1, 0, 1, 0, 2, 0, 0, 1, 3, 0, 0, 0, 1};
    constexpr std::uint32_t material_ids[]{0, 1}, first = 0, second = 1;
    const std::array payloads{bytes(faces), bytes(positions), std::string_view("panel\0", 6), bytes(uv),
                              bytes(transform), bytes(material_ids), bytes(first), std::string_view("a.tga\0", 6),
                              bytes(second), std::string_view("b.tga\0", 6)};
    constexpr auto none = ~std::uint32_t(0);
    struct Chunk { std::uint32_t kind, payload, sibling, child; };
    constexpr Chunk chunks[]{
        {0, none, 7, 1}, {1, 0, 2, 0}, {2, 1, 3, 0}, {4, 2, 4, 0}, {5, 3, 5, 0}, {6, 4, 6, 0}, {10, 5, 0, 0},
        {11, none, 12, 8}, {12, 6, 9, 0}, {13, none, 0, 10}, {14, 6, 11, 0}, {15, 7, 0, 0},
        {11, none, 0, 13}, {12, 8, 14, 0}, {13, none, 0, 15}, {14, 6, 16, 0}, {15, 9, 0, 0},
    };
    constexpr std::uint32_t header = 428, chunk_size = 28, table = header + std::size(chunks) * chunk_size;
    std::string data(table + std::size(payloads) * 8, '\0');
    const auto word = [&](std::size_t offset, std::uint32_t value) { std::memcpy(data.data() + offset, &value, 4); };
    const auto link = [&](unsigned index) { return index ? header + index * chunk_size : 0; };
    data.replace(0, 24, "SurRender database file\x1a", 24);
    data.replace(64, 12, "\xde\xad\xba\xbe\xc0\x01\xbe\xef\0\1\0\0", 12);
    word(92, header);
    word(96, std::size(chunks));
    word(100, table);
    word(104, std::size(payloads));
    for (unsigned i = 0; i < std::size(chunks); ++i) {
        const auto offset = header + i * chunk_size;
        word(offset, chunks[i].kind);
        word(offset + 4, chunks[i].payload);
        word(offset + 12, link(chunks[i].sibling));
        word(offset + 16, link(chunks[i].child));
    }
    for (unsigned i = 0; i < payloads.size(); ++i) {
        word(table + i * 8, data.size());
        word(table + i * 8 + 4, payloads[i].size());
        data += payloads[i];
    }
    save(path, data);
}

using Pixel = std::array<std::uint8_t, 4>;

void save_tga(const fs::path& path, Pixel top, Pixel bottom) {
    std::array<std::uint8_t, 34> file{0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 2, 0, 32, 0x28};
    for (unsigned i = 0; i < 4; ++i) {
        const auto& color = i < 2 ? top : bottom;
        const Pixel bgra{color[2], color[1], color[0], color[3]};
        std::ranges::copy(bgra, file.begin() + 18 + i * 4);
    }
    save(path, bytes(file));
}

Pixel pixel(const OpticsCapture::Upload& texture, unsigned x, unsigned y) {
    const auto i = 4 * (y * texture.width + x);
    return {texture.rgba.at(i), texture.rgba.at(i + 1), texture.rgba.at(i + 2), texture.rgba.at(i + 3)};
}

constexpr Pixel variant_top{0x19, 0x37, 0x5a, 0x9f}, variant_bottom{0xd8, 0x27, 0x66, 0x2a};
constexpr Pixel full_color{0x32, 0x76, 0xba, 0xfe}, additive_color{17, 91, 151, 191};

void make_assets(const fs::path& root) {
    const auto data = root / "data";
    fs::create_directories(data / "medres/24bit");
    save(data / "cube.txt", R"(hx_file="data/panels.hx"; hx_mesh_name_lod0="panel"; scale={2,3,4};)");
    make_mesh(data / "panels.hx");
    save_tga(data / "a.tga", full_color, full_color);
    save_tga(data / "medres/24bit/a.tga", variant_top, variant_bottom);
    save_tga(data / "b.tga", full_color, full_color);
    save_tga(data / "add.tga", additive_color, Pixel{255, 32, 128, 0});
}

struct Fixture {
    explicit Fixture(const fs::path& root, ArtPack art = {})
        : game(root), textures(game, capture, {TextureResolution::medium, TextureDepth::high_color}, true, false,
                               std::move(art)) {}

    void load(std::string_view options, bool texturing, bool fog) {
        scene.enable_texturing = texturing;
        if (fog) {
            scene.lighting.fogStart = 50;
            scene.lighting.fogEnd = 100;
        }
        std::string weather = R"(Environment_Cube {
            env_cube_file="data/unused.txt"; env_cube_file="data/cube.txt"; Env_Cube_File="data/wrong.txt";
            env_cube_mat="data/weather.txt"; persp_scale=.5; persp_scale=-.25;
        )";
        weather.append(options).append("};");
        const CourseSource source{game, terrain, {}, {}, "night", parse_settings("Level_Data.txt", weather), textures,
                                  capture, ModelAxes(Settings{})};
        build_sky(source, scene);
        require(scene.sky.size() == 2, "Distinct face IDs did not produce two panels");
    }

    const OpticsCapture::Upload& image(unsigned id) const {
        return capture.textures.at(scene.sky.at(id).material.baseTexture - 1);
    }

    Installation game;
    HeightField terrain{16, 16, 4, std::vector<float>(16 * 16)};
    OpticsCapture capture;
    TextureLibrary textures;
    CourseScene scene;
};

void uniform_panels(const fs::path& root) {
    save(root / "data/weather.txt", R"(
        material { material_name="b.tga"; texture="data/b.tga"; tex_format=""; }
        material { material_name="A.TGA"; texture="data/a.tga";
                   tex_format="565"; tex_format="4444"; tex_width=4; material_mipmap=0; }
    )");
    Fixture normal(root);
    normal.load("", true, false);
    const auto& panel = normal.capture.meshes.at(normal.scene.sky[0].mesh - 1);
    require(panel.size() == 3 && panel[0].uv0 == glm::vec2(.25f, .875f) && panel[1].uv0 == glm::vec2(.75f, .875f) &&
            glm::length(panel[0].position - glm::vec3(4, -18, 16)) < .00001f &&
            glm::length(panel[1].position - glm::vec3(6, -18, 16)) < .00001f,
            "Sky skipped the HX transform, signed model axes, scale or top-down UV conversion");
    require(normal.scene.sky_perspective.center({850, -1250, 1950}) == glm::vec3(900, -1300, 2000),
            "Signed parallax did not move the sky against the original world reference");
    const auto& packed = normal.image(0);
    const auto& full = normal.image(1);
    require(packed.width == 4 && packed.height == 2 && !packed.generateMips && packed.filter == render::Filter::Linear &&
            pixel(packed, 0, 0) == Pixel{0x11, 0x33, 0x55, 0x99} &&
            pixel(packed, 3, 1) == Pixel{0xdd, 0x22, 0x66, 0x22} &&
            full.generateMips && pixel(full, 0, 0) == full_color,
            "Sky ignored quality precedence, format, width-only resize, case-insensitive HX binding or mip request");

    for (const auto& draw : normal.scene.sky) {
        const auto& mat = draw.material;
        require(mat.blend == render::BlendMode::Opaque && !mat.depthTest && !mat.depthWrite &&
                mat.fog == render::FogMode::None, "Omitted sky type did not select the normal pass shader");
    }
    for (const auto type : {"transparent", "additive"}) {
        const bool transparent = std::string_view(type) == "transparent";
        Fixture blended(root);
        blended.load(std::string(R"(type="normal"; type=")") + type + R"("; Type="normal";)", true, true);
        for (const auto& draw : blended.scene.sky) {
            const auto& mat = draw.material;
            require(mat.blend == (transparent ? render::BlendMode::AlphaBlend : render::BlendMode::Sum) &&
                    mat.depthTest && !mat.depthWrite && mat.fog == render::FogMode::DistanceOnly && mat.baseTexture,
                    "Distinct panel textures defeated the uniform cube shader or changed its fog/depth behavior");
        }
    }

    Fixture untextured(root);
    untextured.load("", false, false);
    require(untextured.capture.textures.empty() && untextured.scene.sky[0].material.baseTexture == 0 &&
            untextured.scene.sky[1].material.baseTexture == 0 &&
            untextured.capture.meshes.at(untextured.scene.sky[0].mesh - 1)[0].position == panel[0].position,
            "Turning off texturing must suppress resource loads without removing cube geometry");
}

void mixed_panels(const fs::path& root) {
    for (const bool cutout : {false, true}) {
        std::string materials = R"(
            material { material_name="a.tga"; texture="data/a.tga"; material_mipmap=0; }
            material { material_name="b.tga"; material_type="additive"; texture="data/b.tga";
                       additive_texture="data/add.tga"; tex_format="8888"; material_mipmap=1;
        )";
        if (cutout) materials += "alpha_test=1;";
        save(root / "data/weather.txt", materials + "};");
        Fixture mixed(root);
        mixed.scene.occlusion.enabled = true;
        mixed.load(R"(type="transparent";)", true, true);
        const auto& normal = mixed.scene.sky[0].material;
        const auto& additive = mixed.scene.sky[1].material;
        const auto blend = cutout ? render::BlendMode::SumCoverage : render::BlendMode::Sum;
        require(normal.blend == render::BlendMode::Opaque && normal.depthTest && normal.depthWrite &&
                normal.fog == render::FogMode::None && additive.blend == blend && additive.depthTest &&
                additive.depthWrite == cutout && additive.fog == render::FogMode::None &&
                mixed.image(1).generateMips && pixel(mixed.image(1), 0, 0) == additive_color &&
                pixel(mixed.image(1), 0, 1)[3] == 0,
                "Mixed polygon shaders lost their texture, alpha coverage or original blend/depth state");
        // Shoot through the second panel, not its adjacent opaque neighbor.
        // The first ray crosses a covered texel; the second crosses its hole.
        auto& occlusion = mixed.scene.occlusion;
        const glm::vec3 eye(0, -18, 16), covered(4, -2.1f, .8f), hole(4, -.3f, .4f);
        mixed.textures.load_coverage(occlusion);
        occlusion.begin(eye, {1, 0, 0}, .1f);
        for (const auto& draw : mixed.scene.sky) occlusion.submit(draw, {}, mixed.scene.sky_radius);
        require(occlusion.visible(eye + covered * .5f) && occlusion.visible(eye + hole * 2.f) &&
                occlusion.visible(eye + covered * 2.f) == !cutout,
                "Sky depth writes must block markers only behind finite covered triangles");
    }
}
// Optional real-pack check: a fully opaque panorama replaces a synthetic
// half-transparent panel. A light behind the original hole must stay visible.
void packed_panels(const fs::path& root, const fs::path& archive) {
    require(!setenv("XDG_DATA_HOME", root.parent_path().c_str(), 1), "Cannot isolate art installation");
    install_art_pack(archive);
    const auto variant = root / "data/levels/alpine/bgr/day/medres/24bit";
    fs::create_directories(variant);
    save_tga(variant / "front1.tga", additive_color, Pixel{255, 32, 128, 0});
    save(root / "data/weather.txt", R"(
        material { material_name="a.tga"; texture="data/a.tga"; }
        material { material_name="b.tga"; material_type="additive"; alpha_test=1;
                   additive_texture="Data/Levels/Alpine/bgr/Day/front1.TGA"; tex_format="8888";
                   tex_width=4; material_mipmap=0; }
    )");
    Fixture mixed(root, ArtPack::load());
    auto& occlusion = mixed.scene.occlusion;
    occlusion.enabled = true;
    mixed.load("", true, false);
    const auto& panel = mixed.image(1);
    require(panel.width > 4 && panel.height > 2 && !panel.generateMips,
            "An authored size override suppressed or shrank the replacement");
    const std::string key = "data/levels/alpine/bgr/day/front1.tga";
    const auto& original = mixed.textures.image(key, "8888");
    require(original.width() == 2 && original.height() == 2 && original.constScanLine(1)[3] == 0,
            "CPU lighting received replacement pixels");
    mixed.textures.load_coverage(occlusion);
    const glm::vec3 eye(0, -18, 16);
    occlusion.begin(eye, {1, 0, 0}, .1f);
    for (const auto& draw : mixed.scene.sky) occlusion.submit(draw, {}, mixed.scene.sky_radius);
    require(!occlusion.visible(eye + glm::vec3(8, -4.2f, 1.6f)) && occlusion.visible(eye + glm::vec3(8, -.6f, .8f)),
            "High-resolution artwork changed marker occlusion");
    mixed.textures.release_sources(true);
    require(mixed.textures.texture(key, {}, {}, false) == mixed.scene.sky[1].material.baseTexture,
            "Reloading a logical resource duplicated the scene upload");
    require(std::move(mixed.textures).take_art_pack_resources() == std::vector{key},
            "Scene report lost or duplicated the logical panorama key");
}
} // namespace

int main(int argc, char** argv) {
    try {
        const QTemporaryDir temp;
        require(temp.isValid(), "Cannot create sky fixture directory");
        const fs::path root = fs::path(temp.path().toStdString()) / "game";
        make_assets(root);
        uniform_panels(root);
        mixed_panels(root);
        if (argc == 2) packed_panels(root, argv[1]);
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
