#include "ground_row.hpp"
#include "ride_surface.hpp"
#include "world.hpp"

#include <QTemporaryDir>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

class GroundPictures final : public render::IRenderer {
    [[noreturn]] static void unexpected() { throw std::runtime_error("Ground loading submitted renderer geometry"); }
public:
    render::TextureHandle createTexture(const render::TextureDesc&) override { return 1; }
    render::Backend backend() const override { unexpected(); }
    const render::Capabilities& capabilities() const override { unexpected(); }
    void updateTexture(render::TextureHandle, std::span<const std::uint8_t>) override { unexpected(); }
    void destroyTexture(render::TextureHandle) override {}
    render::MeshHandle createMesh(const render::MeshDesc&) override { unexpected(); }
    void updateMesh(render::MeshHandle, std::span<const render::Vertex>, std::span<const std::uint32_t>) override { unexpected(); }
    void destroyMesh(render::MeshHandle) override { unexpected(); }
    bool beginFrame(const glm::vec4&) override { unexpected(); }
    void setViewport(const render::Rect&) override { unexpected(); }
    void setScene(const render::SceneParams&) override { unexpected(); }
    void draw(const render::DrawItem&) override { unexpected(); }
    void setCanvas(glm::vec2, const render::Rect&) override { unexpected(); }
    void sprite(const render::Sprite&) override { unexpected(); }
    void endFrame(hr::render::FrameSync) override { unexpected(); }
    bool readback(std::vector<std::uint8_t>&, int&, int&) override { unexpected(); }
    void resize(int, int) override { unexpected(); }
    void setVsync(bool) override { unexpected(); }
    render::FrameStats stats() const override { unexpected(); }
    render::RendererProfile profile() const override { unexpected(); }
    bool deviceLost() const override { unexpected(); }
};

void write(const fs::path& file, std::string_view bytes) {
    std::ofstream output(file, std::ios::binary);
    output.exceptions(std::ios::badbit | std::ios::failbit);
    output << bytes;
}

std::string tile_map(unsigned tiles, char material) {
    std::string bytes{char(tiles), 0, 0, 0, char(tiles), 0, 0, 0};
    for (unsigned i = 0; i < tiles * tiles; ++i) bytes.append({1, 0, 0, 0, char(255), 0, material, 0});
    return bytes;
}

void make_course(const fs::path& root) {
    write(root / "ground.txt", R"(materials_file="palette.txt"; material_binary_map="paint.bin";)");
    write(root / "palette.txt", R"(
        Material_Entry { Config_Entry { material_file="snow.txt"; }; };
        Material_Entry { Config_Entry { material_file="void.txt"; }; };
    )");
    write(root / "snow.txt", R"(texture_file="pixel.tga"; texture_u=.25; texture_v=.5; texture_u_offset=.125; snow_depth=1;)");
    write(root / "void.txt", R"(material_name="Void material"; texture_file="pixel.tga";)");
    constexpr std::array<std::uint8_t, 22> tga{
        0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1, 0, 32, 0x28, 0xa0, 0xa0, 0xa0, 0xff};
    write(root / "pixel.tga", {reinterpret_cast<const char*>(tga.data()), tga.size()});
    write(root / "unit.txt", R"(materials_file="palette.txt"; material_binary_map="unit.bin"; material_map_scale={1,1,0};)");
    write(root / "unit.bin", tile_map(4, 0));
    write(root / "paint.bin", tile_map(2, 0));
    write(root / "paint.bin1", tile_map(1, 1)); // Only the near displayed mip is entirely Void.
    write(root / "paint.bin2", tile_map(1, 0));
    write(root / "paint.bin3", tile_map(1, 0));
}

void stride_lighting(const Installation& game, TextureLibrary& textures, GroundPictures& renderer) {
    HeightField grid{16, 16, 4.f, std::vector<float>(16 * 16)};
    // The fractional and integer kernels deliberately accumulate these in
    // different orders. Aligned near and coarse points are not interchangeable.
    std::fill_n(grid.heights.begin() + 2 * grid.columns, grid.columns, 1.e24f);
    std::fill_n(grid.heights.begin() + 3 * grid.columns, grid.columns, 12.f);
    std::fill_n(grid.heights.begin() + 4 * grid.columns, grid.columns, -1.e24f);
    // Around the odd seam row the fractional kernel samples higher ground
    // than the aligned kernel. A short-range lamp reaches only the latter.
    std::fill_n(grid.heights.begin() + 8 * grid.columns, grid.columns, 8.f);
    CourseSource source{game, grid, {}, "ground.txt", "day", {}, textures, renderer, ModelAxes(Settings{})};
    CourseScene scene;
    scene.ground_detail = GroundDetail::read({}, 2);
    scene.lighting.ambient = glm::vec3(.125f);
    scene.lighting.sun.color = glm::vec3(0);
    scene.shadow_triangles.emplace();
    scene.shadow_radiance.emplace();

    constexpr unsigned seam_x = 4, odd_near_z = 17;
    std::array<GroundSample, 17> seam{};
    sample_ground_row(grid, 0, 4, odd_near_z * 2, seam);
    auto& lamp = scene.lamps.emplace_back();
    lamp.light.position = {seam_x * 4.f, seam[seam_x].height - .5f, odd_near_z * 2.f};
    lamp.light.color = glm::vec3(1, 0, 0);
    lamp.light.range = .75f;
    lamp.intensity = .125f;
    const LampGrid::Lamp footprint{lamp.light.position.x, lamp.light.position.z, lamp.light.range};
    scene.lamp_grid = LampGrid(std::span(&footprint, 1));

    build_ground(source, scene, false);
    const auto& surface = scene.ground_surface;
    const auto& near = surface.levels[0];
    const auto& middle = surface.levels[1];
    const auto& far = surface.levels[2];
    require(near.at(8, 8).height == 0 && middle.at(4, 4).height == 8 && far.at(2, 2).height == 8,
            "Course load welded coarse heights onto the fine-stride surface");
    require(near.at(near.columns, near.rows).paint.first == 1 &&
            middle.at(middle.columns, middle.rows).paint.first == 0 && far.at(far.columns, far.rows).paint.first == 0 &&
            near.seam_paint.back().first == 0,
            "Displayed and sidewall paint at the terminal sample did not use their own mip");
    require(surface.palette[0].snow && !surface.palette[1].snow,
            "Flat painted snow lost its bounce receiver or Void inherited one from its contact defaults");
    const auto ambient_only = vertex_color(scene.lighting.ambient);
    const auto expected_seam = vertex_color(ground_light(
        {seam_x * 4.f, seam[seam_x].height, odd_near_z * 2.f}, seam[seam_x].normal, scene,
        scene.lighting.ambient, 1.f));
    require(expected_seam != ambient_only && middle.at(seam_x, odd_near_z / 2).color == ambient_only &&
            near.at(seam_x * 2, odd_near_z).color == ambient_only &&
            surface.seam_colors[(odd_near_z / 2) * (middle.columns + 1) + seam_x] == expected_seam,
            "Odd seam colors lost their own world row, stride, or prelight");
    require(surface.palette[0].scale == glm::vec2(.25f, .5f) && surface.palette[0].offset.x == .125f &&
            surface.palette[0].texture && surface.palette[1].void_surface && scene.shadow_triangles->empty() &&
            scene.shadow_radiance->empty(),
            "The Void display layer cast shadows or the resident palette lost its texture transform");
}

std::string mask_image(unsigned weight) {
    std::string pixels(18, 0);
    pixels[2] = 2;
    pixels[12] = pixels[14] = 32;
    pixels[16] = 24;
    for (unsigned i = 0; i < 32 * 32; ++i) pixels.append({char(weight), 0, 0});
    return pixels;
}

void powder_layers(const fs::path& root, GroundPictures& renderer) {
    // Several installed non-snow materials have positive snow_depth, and
    // the red markings share the ordinary snow contact characteristics.
    const HeightField grid{16, 16, 4.f, std::vector<float>(256)};
    for (const char* other : {"Snow_red material", "Ice01 material", "River00 material"}) {
        write(root / "snow.txt", R"(material_name="Powder00 material"; snow_depth=1; texture_file="pixel.tga";)");
        write(root / "void.txt", std::string("material_name=\"") + other + "\"; snow_depth=.4; texture_file=\"pixel.tga\";");
        const Installation game(root);
        TextureLibrary textures(game, renderer);
        CourseSource source{game, grid, {}, "ground.txt", "day", {}, textures, renderer, ModelAxes(Settings{})};
        CourseScene scene;
        scene.ground_detail = GroundDetail::read({}, 2);
        scene.wobble_snow = true;
        build_ground(source, scene, false);
        const auto& palette = scene.ground_surface.palette;
        require(palette[0].powder == 1.f && !palette[0].texture && scene.crystals && scene.clods && scene.drifts,
                "Powder still uses the flat ground image");
        require(!palette[1].powder && palette[1].texture && source.cover.snow_depth[1] == .4f,
                "Replacing snow also replaced nonsnow artwork or contact data");
    }
}

void mask_catalog(const fs::path& root) {
    const auto directory = root / "data/levels/village/tracks/easy";
    fs::create_directories(directory);
    write(directory / "resource_config.txt", R"(materials_file="layers.txt"; material_binary_map="generated.bin";)");
    write(root / "layers.txt", R"(
        Material_Entry { Config_Entry { material_file="snow.txt"; blend_map="blue.tga"; }; };
    )");
    const auto missing = inspect_installation(Installation(root)).missing;
    require(std::find(missing.begin(), missing.end(), "blue.tga") != missing.end(),
            "Catalog did not name the missing source mask");
    write(root / "blue.tga", mask_image(100));
    const auto resolved = inspect_installation(Installation(root)).missing;
    require(std::find(resolved.begin(), resolved.end(), "generated.bin") == resolved.end() &&
            std::find(resolved.begin(), resolved.end(), "blue.tga") == resolved.end(),
            "Catalog demanded an optional cache despite a complete mask source");
}

void authored_course(const fs::path& root, GroundPictures& renderer) {
    using namespace std::chrono_literals;
    write(root / "ground.txt", R"(
        binary_map_file="heights.bin"; binary_map_scale=1; height_map_pixel_size=4;
        height_map_delta_file=""; materials_file="palette.txt"; material_binary_map="paint.bin";
    )");
    std::string heights{16, 0, 0, 0, 16, 0, 0, 0};
    heights.resize(8 + 16 * 16 * 4);
    write(root / "heights.bin", heights);
    write(root / "palette.txt", R"(
        Material_Entry { Config_Entry { material_file="snow.txt"; }; };
        Material_Entry { Config_Entry {
            material_file="void.txt"; blend_map="missing.tga"; blend_map="Mask.TGA"; Blend_Map="ignored.tga";
        }; };
    )");
    write(root / "mask.tga", mask_image(255));
    const auto base_stamp = fs::last_write_time(root / "paint.bin");
    fs::last_write_time(root / "mask.tga", base_stamp);
    const Installation game(root);
    const auto course = [&] { return RideSurface(game, "ground.txt"); };
    require(course().sample(0, 0).tile.first == 0, "Equal mask timestamp overrode the complete binary set");
    fs::last_write_time(root / "mask.tga", base_stamp + 2s);
    const auto riding = course();
    require(riding.sample(0, 0).tile.first == 1, "Newer mask failed to replace cached snow for contact");
    TextureLibrary textures(game, renderer);
    CourseSource source{game, riding.terrain(), {}, "ground.txt", "day", {}, textures, renderer, ModelAxes(Settings{})};
    source.cover.map = &riding.material_map();
    CourseScene scene;
    scene.ground_detail = GroundDetail::read({}, 2);
    build_ground(source, scene, false);
    for (unsigned i = 0; i < 3; ++i)
        require(scene.ground_surface.levels[i].at(0, 0).paint.first == 1, "Stale display level after mask import");
    require(!source.replay_materials && scene.warnings.empty(), "Live surface reimported masks or lost a level");
    require(MaterialMap(root / "paint.bin").sample(0, 0).first == 0, "Import overwrote user paint");

    // An unreadable later dependency returns candidate zero even if the first mask is newer.
    write(root / "palette.txt", R"(
        Material_Entry { Config_Entry { material_file="snow.txt"; blend_map="mask.tga"; }; };
        Material_Entry { Config_Entry { material_file="void.txt"; blend_map="absent.tga"; }; };
    )");
    require(course().sample(0, 0).tile.first == 0, "Missing source prevented a complete cache load");
    fs::remove(root / "paint.bin2");
    try {
        const RideSurface invalid(Installation(root), "ground.txt");
        throw std::logic_error("Missing mask not reported after incomplete cache");
    } catch (const std::runtime_error& error) {
        require(std::string_view(error.what()).contains("absent.tga"), "Missing mask diagnostic lost the path");
    }

    // With no reset and zero requested coverage the loaded base survives a failed mip read.
    write(root / "palette.txt", R"(
        Material_Entry { Config_Entry { material_file="snow.txt"; blend_map="mask.tga"; }; };
        Material_Entry { Config_Entry { material_file="void.txt"; blend_map="mask.tga"; }; };
    )");
    write(root / "mask.tga", mask_image(0));
    fs::last_write_time(root / "mask.tga", base_stamp - 2s);
    write(root / "paint.bin", tile_map(2, 1));
    const auto retained = course();
    require(retained.sample(0, 0).tile.first == 1 && retained.material_map().generated_level(2),
            "Failed mip read discarded the installed base before all-masked import");
    write(root / "ground.txt", R"(materials_file="palette.txt";)");
    const HeightField grid{16, 16, 4.f, std::vector<float>(256)};
    CourseSource replay{game, grid, {}, "ground.txt", "day", {}, textures, renderer, ModelAxes(Settings{})};
    CourseScene review;
    review.ground_detail = GroundDetail::read({}, 2);
    build_ground(replay, review, false);
    require(replay.replay_materials && replay.cover.map->sample(0, 0).first == 0 &&
            review.ground_surface.levels[1].at(0, 0).paint.first == 0 && review.warnings.empty(),
            "A mask-only replay did not build its own paint levels");
    write(root / "void.txt", R"(Texture_File="pixel.tga";)");
    try {
        CourseScene invalid;
        build_ground(replay, invalid, false);
        throw std::logic_error("Accepted missing texture name on an unused material");
    } catch (const std::runtime_error& error) {
        require(std::string_view(error.what()).contains("void.txt"), "Unused profile error lost the material path");
    }
}

void unit_control_lattice(const Installation& game, TextureLibrary& textures, GroundPictures& renderer) {
    HeightField grid{64, 64, 1.f, {}};
    grid.heights.reserve(grid.columns * grid.rows);
    for (int z = 0; z < int(grid.rows); ++z)
        for (int x = 0; x < int(grid.columns); ++x)
            grid.heights.push_back(float(3 * (x - 24) * (x - 24) + 6 * (z - 23)));

    CourseSource source{game, grid, {}, "unit.txt", "day", {}, textures, renderer, ModelAxes(Settings{})};
    CourseScene scene;
    scene.ground_detail = GroundDetail::read({}, 2);
    build_ground(source, scene, false);

    const auto& surface = scene.ground_surface;
    const auto& near = surface.levels[0];
    const auto& middle = surface.levels[1];
    const auto& far = surface.levels[2];
    require(surface.step == 2 && near.columns == 32 && middle.columns == 16 && far.columns == 8 &&
            far.rows == 8, "One-unit controls changed the 2/4/8 world-unit draw lattice");

    // G 100c98a0 uses the same three controls on each axis at an aligned
    // interior point, even though subsequent samples advance by different strides.
    const auto& left = near.at(12, 12);
    const auto& right = far.at(4, 3);
    const auto& midpoint = middle.at(7, 6);
    require(std::abs(left.height - 4.f) < .001f &&
            left.height == middle.at(6, 6).height && left.height == far.at(3, 3).height &&
            left.normal == middle.at(6, 6).normal && left.normal == far.at(3, 3).normal &&
            std::abs(right.height - 148.f) < .001f && right.height == near.at(16, 12).height &&
            midpoint.height == near.at(14, 12).height &&
            std::abs((left.height + right.height) * .5f - midpoint.height - 48.f) < .001f,
            "Shared interior samples disagreed or the coarse chord flattened a finer wall sample");
}

void occlusion_fallback(const Installation& game, TextureLibrary& textures, GroundPictures& renderer) {
    HeightField grid{16, 16, 4.f, std::vector<float>(16 * 16)};
    // A bank beyond the center casts ambient shade into the valley.
    std::fill_n(grid.heights.begin() + 10 * grid.columns, 3 * grid.columns, -15.f);
    CourseSource source{game, grid, {}, "ground.txt", "day", {}, textures, renderer, ModelAxes(Settings{})};
    const auto valley = [&](bool rays, bool over_budget, bool horizon) {
        CourseScene scene;
        scene.lighting.sun.color = glm::vec3(0);
        scene.lighting.ambient = glm::vec3(.5f);
        if (rays) {
            scene.lighting.skyRays = 4;
            scene.shadow_triangles.emplace();
            if (over_budget) scene.shadow_inputs = 3 * 3'145'728;
        }
        build_ground(source, scene, horizon);
        return scene.ground_surface.levels[0].at(14, 14).color;
    };
    const auto unshaded = valley(false, false, false);
    const auto shaded = valley(false, false, true);
    require(shaded != unshaded, "Test bank did not occlude the sky");
    require(valley(true, false, true) == unshaded, "Ray receiver was also darkened by the horizon");
    require(valley(true, true, true) == shaded, "Rejected ray scene lost the terrain occlusion fallback");
}

void bounce_fallback(const Installation& game, TextureLibrary& textures, GroundPictures& renderer) {
    HeightField grid{16, 16, .75f, {}};
    for (unsigned z = 0; z < grid.rows; ++z)
        for (int x = -8; x < 8; ++x) grid.heights.push_back(-.25f * x * x);
    CourseSource source{game, grid, {}, "ground.txt", "day", {}, textures, renderer, ModelAxes(Settings{})};
    const auto valley = [&](bool rays, bool raster) {
        CourseScene scene;
        scene.lighting.sun.color = glm::vec3(0);
        scene.lighting.ambient = glm::vec3(.6f);
        scene.snow_bounce = raster;
        if (rays) {
            scene.shadow_triangles.emplace();
            scene.shadow_radiance.emplace();
            scene.shadow_inputs = 3 * 3'145'728;
            scene.lighting.bounceRays = 4;
        }
        build_ground(source, scene, false);
        if (rays)
            require(!scene.shadow_triangles && !scene.shadow_radiance && !scene.lighting.bounceRays,
                    "Budget rejection left secondary rays attached to a partial scene");
        return scene.ground_surface.levels[0].at(9, 8).color;
    };
    const auto reflected = valley(false, true);
    require(reflected != valley(false, false) && reflected == valley(true, false),
            "Budget rejection lost the painted snow's raster bounce");
}

void custom_lattice(const Installation& game, TextureLibrary& textures, GroundPictures& renderer) {
    const HeightField grid{16, 16, .75f, std::vector<float>(16 * 16, 2.f)};
    CourseSource source{game, grid, {}, "ground.txt", "day", {}, textures, renderer, ModelAxes(Settings{})};
    CourseScene scene;
    scene.ground_detail = GroundDetail::read({}, 2);
    scene.shadow_triangles.emplace();
    scene.shadow_radiance.emplace();
    scene.lighting.ambient = {0, .25f, .5f};
    scene.lighting.sun.color = {};
    // Only the upper-right vertex of the first quad lies within range.
    auto& lamp = scene.lamps.emplace_back();
    lamp.light.position = {.75f, 1.5f, 0};
    lamp.light.color = {1, 0, 0};
    lamp.light.range = .6f;
    lamp.intensity = 1;
    const LampGrid::Lamp footprint{lamp.light.position.x, lamp.light.position.z, lamp.light.range};
    scene.lamp_grid = LampGrid(std::span(&footprint, 1));
    build_ground(source, scene, false);
    const auto& surface = scene.ground_surface;
    require(surface.step == .75f && scene.ground_detail.levels() == 1 && surface.levels[1].points.empty() &&
            surface.seam_colors.empty() && surface.levels[0].seam_paint.empty(),
            "A custom step was rounded into the original dyadic seam grid");
    const auto& casters = *scene.shadow_triangles;
    require(casters.size() == 16 * 16 * 6 && casters[0] == glm::vec3(0, 2, 0) &&
            casters[2] == glm::vec3(.75f, 2, .75f) && casters[casters.size() - 2] == glm::vec3(12.f, 2, 12.f),
            "Static level-zero shadow coverage lost the custom course extent or diagonal");
    const auto& hits = *scene.shadow_radiance;
    require(hits.size() == casters.size() / 3 && hits[0] == 0xff7f3f55u && hits[1] == 0xff7f3f00u &&
            hits[2] == hits[0] && hits[3] == hits[0] && hits.back() == hits[1],
            "Terrain hits lost their near-vertex lamps, diagonal order or ground flag");
}
} // namespace

int main() try {
    QTemporaryDir directory;
    require(directory.isValid(), "Cannot create ground fixture");
    const fs::path root(directory.path().toStdString());
    make_course(root);
    const Installation game(root);
    GroundPictures renderer;
    TextureLibrary textures(game, renderer);
    stride_lighting(game, textures, renderer);
    unit_control_lattice(game, textures, renderer);
    custom_lattice(game, textures, renderer);
    occlusion_fallback(game, textures, renderer);
    bounce_fallback(game, textures, renderer);
    powder_layers(root, renderer);
    make_course(root);
    authored_course(root, renderer);
    mask_catalog(root);
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
