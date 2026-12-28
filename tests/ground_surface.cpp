#include "ground_row.hpp"
#include "world.hpp"

#include <QTemporaryDir>
#include <array>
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
    void endFrame() override { unexpected(); }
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
    write(root / "snow.txt", R"(texture_file="pixel.tga"; texture_u=.25; texture_v=.5; texture_u_offset=.125;)");
    write(root / "void.txt", R"(material_name="Void material"; texture_file="pixel.tga";)");
    constexpr std::array<std::uint8_t, 22> tga{
        0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1, 0, 32, 0x28, 0xa0, 0xa0, 0xa0, 0xff};
    write(root / "pixel.tga", {reinterpret_cast<const char*>(tga.data()), tga.size()});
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
    const auto ambient_only = vertex_color(scene.lighting.ambient);
    const auto expected_seam = vertex_color(ground_light(
        {seam_x * 4.f, seam[seam_x].height, odd_near_z * 2.f}, seam[seam_x].normal, scene,
        scene.lighting.ambient, 1.f));
    require(expected_seam != ambient_only && middle.at(seam_x, odd_near_z / 2).color == ambient_only &&
            near.at(seam_x * 2, odd_near_z).color == ambient_only &&
            surface.seam_colors[(odd_near_z / 2) * (middle.columns + 1) + seam_x] == expected_seam,
            "Odd seam colors lost their own world row, stride, or prelight");
    require(surface.palette[0].scale == glm::vec2(.25f, .5f) && surface.palette[0].offset.x == .125f &&
            surface.palette[0].texture && surface.palette[1].void_surface && scene.shadow_triangles->empty(),
            "The Void display layer cast shadows or the resident palette lost its texture transform");
}

void custom_lattice(const Installation& game, TextureLibrary& textures, GroundPictures& renderer) {
    const HeightField grid{16, 16, .75f, std::vector<float>(16 * 16, 2.f)};
    CourseSource source{game, grid, {}, "ground.txt", "day", {}, textures, renderer, ModelAxes(Settings{})};
    CourseScene scene;
    scene.ground_detail = GroundDetail::read({}, 2);
    scene.shadow_triangles.emplace();
    build_ground(source, scene, false);
    const auto& surface = scene.ground_surface;
    require(surface.step == .75f && scene.ground_detail.levels() == 1 && surface.levels[1].points.empty() &&
            surface.seam_colors.empty() && surface.levels[0].seam_paint.empty(),
            "A custom step was rounded into the original dyadic seam grid");
    const auto& casters = *scene.shadow_triangles;
    require(casters.size() == 16 * 16 * 6 && casters[0] == glm::vec3(0, 2, 0) &&
            casters[2] == glm::vec3(.75f, 2, .75f) && casters[casters.size() - 2] == glm::vec3(12.f, 2, 12.f),
            "Static level-zero shadow coverage lost the custom course extent or diagonal");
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
    custom_lattice(game, textures, renderer);
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
