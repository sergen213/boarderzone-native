#include "ride_objects.hpp"
#include "tree_snow.hpp"
#include "world.hpp"

#include <QTemporaryDir>
#include <cmath>
#include <cstring>
#include <fstream>
#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;
constexpr RideBasis identity{1,0,0, 0,1,0, 0,0,1};

void require(bool condition, const char* reason) {
    if (!condition) throw std::runtime_error(reason);
}

// Synthetic SurRender file: a one-sided trunk triangle and a visibly wider,
// taller LOD0. It has the original fir's production resource and mesh names.
void write_models(const fs::path& file) {
    constexpr unsigned header = 428, node = 28, table = header + 10 * node, data = table + 8 * 8;
    constexpr std::array<std::string_view, 2> names{"tree_fir_1_space_object", "tree_fir_1_lod0"};
    constexpr std::array model_points{
        std::array{0.f,-2.f,-.65f, 0.f,-2.f,.65f, 0.f,0.f,0.f},
        std::array{-2.f,-1.f,-1.8f, 2.f,-1.f,1.8f, 0.f,-6.f,0.f}};
    constexpr unsigned kinds[]{1, 2, 4, 6};
    constexpr std::uint32_t face[]{0, 1, 2};
    constexpr float basis[]{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    std::vector<char> bytes(data);
    const auto word = [&](unsigned offset, std::uint32_t value) { std::memcpy(bytes.data() + offset, &value, 4); };
    std::memcpy(bytes.data(), "SurRender database file\x1a", 24);
    std::memcpy(bytes.data() + 64, "\xde\xad\xba\xbe\xc0\x01\xbe\xef\0\1\0\0", 12);
    word(92, header);
    word(96, 10);
    word(100, table);
    word(104, 8);
    for (unsigned i = 0; i < names.size(); ++i) {
        const unsigned root = header + 5 * node * i;
        word(root + 4, 0xffffffffu);
        if (!i) word(root + 12, root + 5 * node);
        word(root + 16, root + node);
        const auto add = [&](unsigned field, const void* payload, unsigned length) {
            const unsigned address = root + (field + 1) * node, index = 4 * i + field;
            word(address, kinds[field]);
            word(address + 4, index);
            if (field != 3) word(address + 12, address + node);
            word(table + 8 * index, unsigned(bytes.size()));
            word(table + 8 * index + 4, length);
            const auto* first = static_cast<const char*>(payload);
            bytes.insert(bytes.end(), first, first + length);
        };
        add(0, face, sizeof(face));
        add(1, model_points[i].data(), sizeof(model_points[i]));
        add(2, names[i].data(), unsigned(names[i].size() + 1));
        add(3, basis, sizeof(basis));
    }
    std::ofstream(file, std::ios::binary).write(bytes.data(), bytes.size());
}

void create_assets(const fs::path& root) {
    constexpr auto fir = "data/levels/forest/objects/tree_fir_1/tree_fir_1.hx";
    fs::create_directories((root / fir).parent_path());
    fs::create_directories(root / "data/general/day");
    write_models(root / fir);
    // A vehicle can reuse the same collision sound and the same mesh label;
    // its actual non-tree source must still win as a vehicle.
    fs::copy_file(root / fir, root / "data/truck.hx");
    std::ofstream(root / "data/detail_config.txt") << "object_location_offset_x=0; object_location_offset_z=0;";
    std::ofstream(root / "data/general/system_classes.txt") << "resource_handler { object_default_x_angle=0; }";
    std::ofstream(root / "data/general/day/object_classes.txt") << "// no overrides";
    std::ofstream(root / "data/general/object_classes.txt") << R"(
        Truck_Class { trimesh_file="data/truck.txt"; collision_sound_file="data/snd/gen_coll.au"; }
        Tree_Fir_1_Class { trimesh_file_2="data/fir.txt"; collision_sound_file="data/snd/gen_coll.au"; }
    )";
    const auto model = [&](const char* config, const char* hx) {
        std::ofstream(root / config) << "hx_file=\"" << hx << R"("; scale={1,1,1};
            hx_mesh_name_lod0="tree_fir_1_lod0"; hx_mesh_name_space_model="tree_fir_1_space_object";
        )";
    };
    model("data/truck.txt", "data/truck.hx");
    model("data/fir.txt", fir);
    std::ofstream(root / "data/object_data.txt") << R"(
        Truck { loc={10,0,12}; }
        Tree_Fir_1 { loc={12,0,12}; }
    )";
}

std::optional<SweepHit> sweep(std::span<const RideObject> meshes, glm::vec3 from, glm::vec3 to) {
    RideBody a{}, b{};
    a.position = from;
    b.position = to;
    a.rotation = b.rotation = identity;
    const RideHull shape{};
    return sweep_ride_objects(a, shape, b, shape, (to - from) * 5.f, meshes);
}

class SnowPictures final : public render::IRenderer {
public:
    std::array<std::vector<render::Vertex>, 3> meshes;
    std::vector<render::DrawItem> draws;
    unsigned created = 0;

    render::MeshHandle createMesh(const render::MeshDesc&) override { return ++created; }
    void updateMesh(render::MeshHandle h, std::span<const render::Vertex> data,
                    std::span<const std::uint32_t> faces) override {
        auto& out = meshes.at(h - 1);
        for (const auto index : faces) require(index < data.size(), "Snow drew uninitialized vertices");
        out.assign(data.begin(), data.end());
    }
    void draw(const render::DrawItem& draw) override { draws.push_back(draw); }
    bool deviceLost() const override { return false; }
    void destroyMesh(render::MeshHandle) override {}

    [[noreturn]] static void unexpected() { throw std::runtime_error("Unexpected tree snow renderer call"); }
    render::Backend backend() const override { unexpected(); }
    const render::Capabilities& capabilities() const override { unexpected(); }
    render::TextureHandle createTexture(const render::TextureDesc&) override { unexpected(); }
    void updateTexture(render::TextureHandle, std::span<const std::uint8_t>) override { unexpected(); }
    void destroyTexture(render::TextureHandle) override { unexpected(); }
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
};

void fixture(const fs::path& root) {
    create_assets(root);
    const Installation game(root);
    const HeightField grid{32, 32, 1, std::vector<float>(32 * 32)};
    constexpr auto course = "data/resource_config.txt";
    const RideObjects source_objects(game, grid, course, "day");
    const auto objects = source_objects.objects();
    const auto accepted = sweep(objects, {11,-1.5f,12}, {13,-1.5f,12});
    require(accepted && accepted->tree_impact, "Crossing a fir trunk did not report a real tree hit");
    const auto& impact = *accepted->tree_impact;
    require(impact.placement == 2 && impact.position == glm::vec3(12,-1.5f,12) && impact.approach_speed == 10.f,
            "Hit must carry the winning mesh contact, authored record and incoming normal speed");
    require(impact.crown_low == glm::vec3(10,-6,10.2f) && impact.crown_high == glm::vec3(14,-1,13.8f),
            "The crown must follow visual LOD0, not the trunk's space mesh");
    require(!sweep(objects, {11,-1.5f,12.64f}, {13,-1.5f,12.64f}),
            "A near miss inside the mesh's broad-phase radius produced a hit");
    require(!sweep(objects, {13,-1.5f,12}, {11,-1.5f,12}), "The back of a collision face reported a hit");
    const auto truck = sweep(objects, {9,-1.5f,12}, {13,-1.5f,12});
    require(truck && !truck->tree_impact && truck->collision_sound.file == accepted->collision_sound.file,
            "The first obstacle wins; a generic crash sound does not identify snow-bearing trees");

    SnowPictures picture;
    TextureLibrary textures(game, picture);
    CourseSource source{game, grid, "data/", course, "day", {}, textures, picture, ModelAxes(Settings{})};
    CourseScene scene;
    auto& camera = scene.lighting;
    camera.cameraPosition = {12, -2.7f, 5};
    camera.view = glm::lookAt(camera.cameraPosition, glm::vec3(12,-2.7f,12), glm::vec3(0,-1,0));
    camera.projection = glm::perspective(1.2f, 1.4f, .1f, 100.f);
    TreeSnow snow;
    snow.load(source, scene, 3.f);
    const auto advance = [&](unsigned ticks) { while (ticks--) snow.step(nullptr); };
    advance(100);
    require(snow.draw(picture) == 0, "A vehicle collision produced a tree shower");
    const auto tap = sweep(objects, {11.99f,-1.5f,12}, {12.01f,-1.5f,12});
    require(tap && tap->tree_impact, "The weak-touch fixture did not intersect the tree");
    snow.step(&*tap->tree_impact);
    advance(100);
    require(snow.draw(picture) == 0, "A weak contact shook a whole tree");

    const auto shower = [&](bool sample_early, bool strike_twice) {
        snow.reset();
        picture.draws.clear();
        snow.step(&impact);
        if (sample_early) require(snow.draw(picture) == 0, "Boughs should release in delayed groups");
        advance(34);
        snow.step(strike_twice ? &impact : nullptr);
        advance(45);
        const auto visible = snow.draw(picture);
        require(visible > 50 && picture.draws.size() == 3, "Snow did not separate into clumps, grains and dust");
        for (const auto& draw : picture.draws)
            require(draw.material.depthTest && draw.material.depthWrite == (draw.material.blend == render::BlendMode::Opaque),
                    "The shower draws through course geometry or its dust occludes other objects");
        return picture.meshes;
    };
    const auto once = shower(true, false);
    const auto again = shower(false, true);
    for (unsigned kind = 0; kind < once.size(); ++kind) {
        require(once[kind].size() == again[kind].size(), "The same tree released twice or redraw affected the simulation");
        for (unsigned i = 0; i < once[kind].size(); ++i)
            require(once[kind][i].position == again[kind][i].position && once[kind][i].color == again[kind][i].color,
                    "The same hit and fixed ticks did not reproduce the exact shower");
    }
    for (unsigned i = 0; i < once[2].size(); i += 17) {
        const auto& core = once[2][i];
        require(core.position.y < 0 && (once[2][i + 9].color >> 24) == 0,
                "Billows must fall above terrain with a feathered edge");
    }
    advance(850);
    require(snow.draw(picture) == 0, "The shower did not clear after its airborne and settled lifetimes");
    snow.step(&impact);
    advance(80);
    require(snow.draw(picture) == 0, "A bare bough released again after its effects expired");
}

// Optional installed-data observation: pick a genuine Village Easy trunk face
// and cross its interior along the normal. The normal, hit point and placement
// come from the same collision code as the live game, not render proximity.
void installed(const fs::path& root) {
    constexpr auto course = "data/levels/village/tracks/easy/resource_config.txt";
    const Installation game(root);
    const auto grid = read_terrain(game, course);
    const RideObjects scenery(game, grid, course, "day");
    for (const auto& object : scenery.objects()) {
        if (!object.tree_crown) continue;
        for (const auto& face : object.triangles) {
            const auto normal = glm::normalize(glm::cross(face[1] - face[0], face[2] - face[0]));
            if (std::abs(normal.y) > .4f) continue;
            const auto point = object.world_point((face[0] + face[1] + face[2]) / 3.f);
            const auto hit = sweep(scenery.objects(), point + 1.5f * normal, point - .15f * normal);
            if (hit && hit->tree_impact && hit->tree_impact->placement == object.placement &&
                glm::distance(hit->tree_impact->position, point) < .02f) {
                std::cout << "Village Easy tree record " << object.placement << " hit at (" << point.x << ", "
                          << point.y << ", " << point.z << ") with " << hit->tree_impact->approach_speed << " m/s\n";
                return;
            }
        }
    }
    throw std::runtime_error("No actual Village Easy tree collision was observed");
}
} // namespace

int main(int argc, char** argv) try {
    const QTemporaryDir temporary;
    require(temporary.isValid(), "Cannot create tree collision fixture");
    fixture(temporary.path().toStdString());
    if (argc == 2) installed(argv[1]);
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
