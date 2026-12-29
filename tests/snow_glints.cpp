#include "snow_glints.hpp"
#include "world.hpp"

#include <QTemporaryDir>
#include <fstream>
#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

class Pictures final : public render::IRenderer {
    [[noreturn]] static void unexpected() { throw std::runtime_error("Unexpected glint renderer operation"); }
public:
    std::vector<render::Vertex> vertices;
    unsigned submissions = 0;
    render::Backend backend() const override { unexpected(); }
    const render::Capabilities& capabilities() const override { unexpected(); }
    render::TextureHandle createTexture(const render::TextureDesc&) override { unexpected(); }
    void updateTexture(render::TextureHandle, std::span<const std::uint8_t>) override { unexpected(); }
    void destroyTexture(render::TextureHandle) override { unexpected(); }
    render::MeshHandle createMesh(const render::MeshDesc& mesh) override {
        indices.assign(mesh.indices.begin(), mesh.indices.end());
        return 1;
    }
    void updateMesh(render::MeshHandle, std::span<const render::Vertex> data, std::span<const std::uint32_t> faces) override {
        vertices.assign(data.begin(), data.end());
        if (!faces.empty()) indices.assign(faces.begin(), faces.end());
    }
    void destroyMesh(render::MeshHandle) override { unexpected(); }
    bool beginFrame(const glm::vec4&) override { unexpected(); }
    void setViewport(const render::Rect&) override { unexpected(); }
    void setScene(const render::SceneParams&) override { unexpected(); }
    void draw(const render::DrawItem& item) override {
        require(item.material.depthTest && !item.material.depthWrite && item.material.blend == render::BlendMode::Additive,
                "Glint can shine through scenery or occlude another effect");
        require(item.firstIndex + item.indexCount <= indices.size() && item.indexCount == vertices.size() / 5 * 12,
                "Glint drew the wrong triangle prefix");
        for (auto index : std::span(indices).subspan(item.firstIndex, item.indexCount))
            require(index < vertices.size(), "Glint drew outside its active vertex range");
        ++submissions;
    }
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
    std::vector<std::uint32_t> indices;
};

constexpr unsigned size = 48;

void write_shadow_map(const fs::path& file, char darkness) {
    constexpr char header[]{1, 0, 0, 0, size, 0, 0, 0, size, 0, 0, 0};
    std::ofstream output(file, std::ios::binary);
    output.exceptions(std::ios::badbit | std::ios::failbit);
    output.write(header, sizeof(header));
    output << std::string(size * size, darkness);
}

// Each cell has a non-planar set of heights, so a bilinear or wrong-diagonal
// receiver can put points on the wrong side of the actual depth surface.
float terrain_height(unsigned x, unsigned z) {
    return .09f * x + .05f * z + .35f * ((x + z) % 2);
}

float rendered_height(glm::vec3 point) {
    const auto x = unsigned(point.x / 2.f), z = unsigned(point.z / 2.f);
    const float u = point.x / 2.f - x, v = point.z / 2.f - z;
    const float ne = terrain_height(x + 1, z), sw = terrain_height(x, z + 1);
    if (u + v <= 1.f) return (1.f - u - v) * terrain_height(x, z) + u * ne + v * sw;
    return (u + v - 1.f) * terrain_height(x + 1, z + 1) + (1.f - v) * ne + (1.f - u) * sw;
}

void surface_and_sun(const fs::path& root) {
    write_shadow_map(root / "lit.bin", 0);
    write_shadow_map(root / "shade.bin", char(255));
    const Installation game(root);
    const HeightField grid{size, size, 2.f, std::vector<float>(size * size)};
    Pictures pictures;
    TextureLibrary textures(game, pictures);
    CourseSource source{game, grid, {}, {}, "day", {}, textures, pictures, ModelAxes(Settings{})};
    CourseScene scene;
    auto& lattice = scene.ground_surface.levels.front();
    lattice.columns = lattice.rows = size;
    for (unsigned z = 0; z <= size; ++z)
        for (unsigned x = 0; x <= size; ++x)
            lattice.points.push_back({terrain_height(x, z), {0, -1, 0}, 0, {0, 0, 255, 0}});
    scene.trail_shadows = read_ground_shadows(game, grid, "lit", scene.warnings);
    scene.ground_surface.palette[2].void_surface = true;
    SnowCover snow;
    snow.softness[0] = snow.softness[2] = .5f;

    auto& camera = scene.lighting;
    const glm::vec3 eye(48.f, -3.f, 36.f), target(48.f, 3.f, 52.f);
    camera.cameraPosition = eye;
    camera.view = glm::lookAt(eye, target, glm::vec3(0, -1, 0));
    camera.projection = glm::perspective(1.25f, 16.f / 9.f, .5f, 100.f);
    camera.sun.direction = glm::normalize(glm::vec3(-.25f, 1.f, -.5f));
    camera.sun.color = {.9f, .8f, .6f};
    SnowGlints glints;
    glints.load(source);

    const auto prepare = [&](int w = 768, int h = 432) { return glints.prepare(pictures, scene, snow, w, h); };
    const auto count = prepare();
    glints.draw(pictures);
    require(count > 0 && count <= 32 && pictures.submissions == 1, "Lit snow did not produce a bounded visible batch");
    const auto first = pictures.vertices;
    for (unsigned i = 0; i < first.size(); ++i) {
        const auto& vertex = first[i];
        const float gap = rendered_height(vertex.position) - vertex.position.y;
        require(gap > 0 && gap < .03f, "A snow glint floats above or clips into a different receiver plane");
        const auto alpha = vertex.color >> 24;
        require(i % 5 ? alpha == 0 : alpha > 0, "Glint has a hard edge or no visible core");
    }

    const auto check_hidden = [&](const char* message) {
        require(prepare() == 0, message);
        glints.draw(pictures);
        require(pictures.submissions == 1, "An empty preparation submitted stale glints from the last view");
    };
    camera.cameraPosition.y = 8;
    check_hidden("The camera below the terrain could see ground glints");
    camera.cameraPosition = eye;
    camera.sun.direction = -camera.sun.direction;
    check_hidden("The back-lit snow face glinted");
    camera.sun.direction = -camera.sun.direction;

    scene.trail_shadows = read_ground_shadows(game, grid, "shade", scene.warnings);
    check_hidden("A receiver in a baked sun shadow glinted");
    scene.trail_shadows = read_ground_shadows(game, grid, "lit", scene.warnings);
    for (auto& point : lattice.points) point.paint.first = 1;
    check_hidden("Displayed asphalt glinted despite zero snow response");
    for (auto& point : lattice.points) point.paint.first = 2;
    check_hidden("A void material with snow-like physics glinted");
    for (auto& point : lattice.points) point.paint.first = 0;

    require(prepare(1536, 864) == count, "The resolution or skipped frames changed the number of glints");
    require(first.size() == pictures.vertices.size(), "Revisiting the same camera changed the batch geometry");
    for (unsigned i = 0; i < first.size(); ++i)
        require(first[i].position == pictures.vertices[i].position && first[i].color == pictures.vertices[i].color,
                "Revisiting the same camera changed the glint locations or brightness");
    glints.draw(pictures);
    require(pictures.submissions == 2, "Glints did not resume when returning to a lit receiver");
}
} // namespace

int main() {
    try {
        QTemporaryDir scratch;
        require(scratch.isValid(), "Could not create snow glint fixture directory");
        surface_and_sun(scratch.path().toStdString());
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
