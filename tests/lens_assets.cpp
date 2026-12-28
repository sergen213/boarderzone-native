#include "course_view.hpp"
#include "lamp_halos.hpp"
#include "optics_capture.hpp"
#include "sun_flare.hpp"

#include <QTemporaryDir>
#include <array>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {
using namespace boarder;
using Pixel = std::array<std::uint8_t, 4>;
constexpr render::Rect viewport{0, 0, 640, 480};
constexpr float visibility_width = 100;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void write_texture(const fs::path& path, std::uint8_t width, Pixel bgra) {
    const std::array<std::uint8_t, 18> header{0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, width, 0, 2, 0, 32, 0x28};
    std::ofstream out(path, std::ios::binary);
    out.exceptions(std::ios::failbit | std::ios::badbit);
    out.write(reinterpret_cast<const char*>(header.data()), header.size());
    for (unsigned i = 0; i < 2u * width; ++i)
        out.write(reinterpret_cast<const char*>(bgra.data()), bgra.size());
}

struct Fixture {
    explicit Fixture(const fs::path& root) : game(root) {
        scene.lighting.projection = projection(viewport.w, viewport.h, original_vertical_fov);
        scene.occlusion.begin({}, {0, 0, -1}, .1f);
        auto& halo = scene.lamps.emplace_back().halo;
        halo.position = {0, 0, -10};
        halo.glow = halo.centre = {{1, 1}, .15f, .95f};
        halo.fade_start_squared = 1000;
        halo.fade_end_squared = 10000;
        scene.lamp_carriers.push_back({{{-1, -1, -11}, {1, 1, -9}}, 0, 1});
    }

    CourseSource source(std::string_view text) {
        return {game, terrain, {}, {}, "sunset", parse_settings("Level_Data.txt", text), textures,
                renderer, ModelAxes(Settings{})};
    }

    void paint(LampHalos& lamps) {
        renderer.draws.clear();
        probes.begin(scene.lighting, viewport, scene.occlusion);
        require(lamps.draw_glows(renderer, scene, probes, visibility_width) == 1 &&
                lamps.draw_centres(renderer, scene, probes) == 1 && renderer.draws.size() == 2,
                "Both visible lamp layers should still draw");
    }

    void paint(SunFlare& flare) {
        renderer.draws.clear();
        probes.begin(scene.lighting, viewport, scene.occlusion);
        const auto sun = flare.project(scene, viewport.w, viewport.h, visibility_width, probes);
        flare.draw(renderer, scene, sun, probes);
    }

    render::TextureHandle binding(std::size_t layer) const { return renderer.draws.at(layer).material.baseTexture; }

    const OpticsCapture::Upload& upload(std::size_t layer) const {
        return renderer.textures.at(binding(layer) - 1);
    }

    Installation game;
    HeightField terrain;
    OpticsCapture renderer;
    TextureLibrary textures{game, renderer, {.depth = TextureDepth::high_color}};
    CourseScene scene;
    DazzleProbes probes;
};

Pixel texel(const OpticsCapture::Upload& image) {
    return {image.rgba.at(0), image.rgba.at(1), image.rgba.at(2), image.rgba.at(3)};
}

void lamp_requests(const fs::path& root) {
    Fixture fixture(root);
    LampHalos separate;
    separate.load(fixture.source(R"(Light_Class {
        dazzle_texture_width=2; dazzle_texture_use_mipmap=0;
        dazzle_centre_texture_name="testdata/flake.tga";
        dazzle_centre_texture_format="4444"; dazzle_centre_texture_height=1;
    };)"), fixture.scene);
    fixture.paint(separate);
    const auto& glow = fixture.upload(0);
    const auto& centre = fixture.upload(1);
    require(glow.width == 2 && glow.height == 2 && !glow.generateMips && glow.filter == render::Filter::Linear &&
            texel(glow) == Pixel{24, 44, 181, 255}, "Glow lost its width, inherited height, mip mode, or RGB565 format");
    require(centre.width == 4 && centre.height == 1 && centre.generateMips &&
            texel(centre) == Pixel{17, 34, 187, 119}, "Named centre did not use its own size, mip mode, and RGBA4444 format");
    const auto glow_handle = fixture.binding(0);

    LampHalos full;
    full.load(fixture.source(R"(Light_Class {
        dazzle_centre_texture_name="testdata/flake.tga"; dazzle_centre_texture_format="";
    };)"), fixture.scene);
    fixture.paint(full);
    require(texel(fixture.upload(1)) == Pixel{30, 45, 179, 114},
            "Explicitly empty centre format inherited automatic high-color conversion");

    LampHalos shared;
    const auto upload_count = fixture.renderer.textures.size();
    shared.load(fixture.source(R"(Light_Class {
        dazzle_texture_width=2; dazzle_texture_use_mipmap=0;
        dazzle_centre_texture_name=""; dazzle_centre_texture_width=3;
        dazzle_centre_texture_format="4444"; dazzle_centre_texture_use_mipmap=1;
    };)"), fixture.scene);
    fixture.paint(shared);
    require(fixture.binding(0) == glow_handle && fixture.binding(1) == glow_handle &&
            fixture.renderer.textures.size() == upload_count,
            "Unnamed centre did not draw with the glow's resized, base-only texture");
}

void flare_requests(const fs::path& root) {
    Fixture fixture(root);
    SunFlare flare;
    for (const unsigned count : {6u, 7u}) {
        const auto authored = "Light_Class { sun_flare_count=" + std::to_string(count) + R"(;
            sun_flare_direction={0,0,-1}; sun_flare_sample_area=8; sun_flare_filter=1;
            sun_flare_size_0=10; sun_flare_size_1=10; sun_flare_size_2=10; sun_flare_size_3=10;
            sun_flare_size_4=10; sun_flare_size_5=10; sun_flare_size_6=10;
            sun_flare_texture_name_0="testdata/flake.tga";
            sun_flare_texture_name_5="TESTDATA/FLAKE.TGA";
            sun_flare_texture_name_6="testdata/ghost.tga";
        };)";
        flare.load(fixture.source(authored), fixture.scene);
        fixture.paint(flare);
        require(fixture.renderer.draws.size() == count && fixture.binding(0) &&
                !fixture.binding(1) && fixture.binding(0) == fixture.binding(5),
                "Named flares did not share their image, or an unnamed layer lost its null-texture draw");
        if (count == 7) {
            require(fixture.binding(6) != fixture.binding(0) && fixture.upload(6).width == 2 &&
                    !fixture.upload(6).generateMips && fixture.upload(6).filter == render::Filter::Linear,
                    "Seventh flare did not bind its own base-only image");
        }
        const auto& image = fixture.upload(0);
        require(image.width == 4 && image.height == 2 && !image.generateMips &&
                image.filter == render::Filter::Linear && texel(image) == Pixel{17, 34, 187, 119},
                "Flare did not use the automatic asset format and base-only sampling at the source extent");
    }
}

void suppressed_requests(const fs::path& root) {
    Fixture fixture(root);
    fixture.scene.enable_texturing = false;
    auto source = fixture.source(R"(Light_Class {
        dazzle_texture_name="missing.tga"; dazzle_centre_texture_name="missing.tga";
        sun_flare_count=1; sun_flare_direction={0,0,-1}; sun_flare_sample_area=8;
        sun_flare_size_0=10; sun_flare_texture_name_0="missing.tga";
    };)");
    LampHalos lamps;
    lamps.load(source, fixture.scene);
    fixture.paint(lamps);
    require(!fixture.binding(0) && !fixture.binding(1), "Texturing off did not bind null for both lamp layers");
    SunFlare flare;
    flare.load(source, fixture.scene);
    fixture.paint(flare);
    require(fixture.renderer.draws.size() == 1 && !fixture.binding(0) && fixture.renderer.textures.empty(),
            "Texturing off must leave the flare draw without touching texture files");
}
} // namespace

int main() try {
    QTemporaryDir directory;
    require(directory.isValid(), "Cannot create lens assets fixture");
    const fs::path root(directory.path().toStdString());
    fs::create_directory(root / "testdata");
    write_texture(root / "testdata/flake.tga", 4, {179, 45, 30, 114});
    write_texture(root / "testdata/ghost.tga", 2, {31, 145, 250, 190});
    lamp_requests(root);
    flare_requests(root);
    suppressed_requests(root);
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
