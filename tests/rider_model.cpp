#include "board_config.hpp"
#include "pose.hpp"
#include "remote_rider.hpp"
#include "review_actor.hpp"
#include "rider_model.hpp"
#include "rival_pilot.hpp"
#include "workspace.hpp"
#include "world.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <numbers>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace boarder;

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

struct Binary {
    std::string data;
    void word(std::uint32_t value) {
        for (unsigned i = 0; i < 32; i += 8) data.push_back(static_cast<char>(value >> i));
    }
    void number(float value) { word(std::bit_cast<std::uint32_t>(value)); }
    void name(std::string_view value) { data.append(value); data.push_back('\0'); }
};

std::string triangle_mesh(const std::array<float, 9>& positions) {
    const std::uint32_t face[]{0, 1, 2}, material[]{0};
    const float uv[]{0, 0, 1, 0, 0, 1};
    const float affine[]{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    const auto bytes = [](const auto& value) {
        return std::string_view(reinterpret_cast<const char*>(&value), sizeof(value));
    };
    constexpr std::array kinds{1u, 2u, 4u, 5u, 6u, 10u};
    const std::array blocks{bytes(face), bytes(positions), bytes("shape"), bytes(uv), bytes(affine), bytes(material)};
    constexpr auto node = [](unsigned index) { return 428 + index * 28; };
    constexpr unsigned table = node(kinds.size() + 1);
    std::string data(table + blocks.size() * 8, '\0');
    data.replace(0, 24, "SurRender database file\x1a", 24);
    data.replace(64, 12, "\xde\xad\xba\xbe\xc0\x01\xbe\xef\0\1\0\0", 12);
    const auto store = [&](unsigned offset, std::uint32_t value) {
        if constexpr (std::endian::native == std::endian::big) value = std::byteswap(value);
        std::memcpy(data.data() + offset, &value, sizeof(value));
    };
    store(92, node(0)); store(96, kinds.size() + 1); store(100, table); store(104, blocks.size());
    store(node(0) + 4, 0xffffffffu);
    store(node(0) + 16, node(1));
    for (unsigned i = 0; i < blocks.size(); ++i) {
        store(node(i + 1), kinds[i]);
        store(node(i + 1) + 4, i);
        if (i + 1 < blocks.size()) store(node(i + 1) + 12, node(i + 2));
        store(table + i * 8, data.size());
        store(table + i * 8 + 4, blocks[i].size());
        data.append(blocks[i]);
    }
    return data;
}

void write_assets(const fs::path& root, bool remote = false) {
    const auto save = [&](std::string_view path, std::string_view bytes) {
        const auto file = root / path;
        fs::create_directories(file.parent_path());
        std::ofstream stream(file, std::ios::binary);
        stream.exceptions(std::ios::badbit | std::ios::failbit);
        stream.write(bytes.data(), bytes.size());
    };
    save("data/general/system_classes.txt", "resource_handler { object_default_x_angle=0; };");
    save("data/characters/player_types.txt", R"(
        player { player_config_file="rider.txt"; bone_config_file="bones.txt"; mesh_config_file="mesh.txt"; };
    )");
    // The leg solver limits reach in authored units (minimum 25, leave
    // 10 before full extension). Match the two 40-unit links in pose.cpp.
    const float units = remote ? 64.f : 1.f;
    save("rider.txt", remote ? "uniform_scale=.015625;" : "uniform_scale=1;");
    save("bones.txt", R"(
        bone_config { def_skl="rig.skl"; info_skin="rig.skn"; };
        sequence_data { seq { handle="canting_down0"; filename="rig.skl"; }; };
        info_skin {
            skin_point { handle="point_lfoot"; };
            skin_point { handle="point_rfoot"; };
            skin_point { handle="point_board_triangle"; };
        };
    )");
    save("mesh.txt", remote ? R"(
        skin {
            mesh_file="body.hx"; skin_file="rig.skn";
            skin_name_lod0="body"; skin_mesh_name_lod0="shape"; visible_pixel_radius_lod0=2;
            skin_name_lod4="body"; skin_mesh_name_lod4="shape"; visible_pixel_radius_lod4=.5;
        };
        mat_list { material { material_name="untextured"; }; };
    )" : R"(
        skin { mesh_file="body.hx"; skin_file="rig.skn"; skin_name="body"; skin_mesh_name="shape"; visible_pixel_radius=0; };
        mat_list { material { material_name="untextured"; }; };
    )");
    save("board.txt", R"(tri_file="tri.txt"; mat_file="mat.txt";)");
    save("tri.txt", R"(hx_file="deck.hx"; hx_mesh_name_lod0="shape"; scale={1,1,1};)");
    save("mat.txt", R"(material { material_name="untextured"; };)");
    save("body.hx", triangle_mesh({0,0,0, units,0,0, 0,units,0}));
    save("deck.hx", triangle_mesh({0,0,0, 1,0,0, 0,0,1}));

    Binary clip;
    clip.name("BONE"); clip.word(remote ? 7 : 1); clip.number(1);
    const auto track = [&](std::string_view bone, std::string_view parent, glm::vec2 translation) {
        const bool root_track = parent == "scene";
        clip.name("SIGN"); clip.name(bone); clip.name(parent); clip.word(2); clip.word(root_track);
        for (float time : {0.f, 1.f}) {
            clip.number(time); clip.number(0); clip.number(0);
            clip.number(remote && root_track && time == 1.f ? -1.5f * std::numbers::pi_v<float> : 0.f);
            clip.number(translation.x * units); clip.number(translation.y * units); clip.number(0);
        }
    };
    track("root", "scene", {0, 0});
    if (remote) {
        track("Bip01 L Thigh", "root", {.3125f, 0});
        track("Bip01 L Calf", "Bip01 L Thigh", {.375f, -.5f});
        track("Bip01 L Foot", "Bip01 L Calf", {-.375f, -.5f});
        track("Bip01 R Thigh", "root", {-.3125f, 0});
        track("Bip01 R Calf", "Bip01 R Thigh", {.375f, -.5f});
        track("Bip01 R Foot", "Bip01 R Calf", {-.375f, -.5f});
    }
    clip.name("SIGN"); clip.name("SIGN");
    save("rig.skl", clip.data);

    Binary skin;
    skin.name("SKIN"); skin.word(4); skin.word(remote ? 3 : 1); skin.word(0); skin.name("root");
    if (remote) {
        skin.word(1); skin.name("Bip01 L Foot");
        skin.word(2); skin.name("Bip01 R Foot");
    }
    const auto part_header = [&](std::string_view name, unsigned vertices) {
        skin.name("SIGN"); skin.name(name); skin.word(vertices);
    };
    const auto influence = [&](unsigned bone, glm::vec2 point, unsigned vertex) {
        skin.word(bone); skin.number(point.x * units); skin.number(point.y * units); skin.number(0);
        skin.number(1); skin.word(vertex);
    };
    part_header("body", 3);
    if (remote) {
        influence(1, {0, 0}, 0);
        influence(2, {0, 0}, 1);
        influence(1, {0, -.125f}, 2);
    } else {
        influence(0, {0, 0}, 0);
        influence(0, {1, 0}, 1);
        influence(0, {0, 1}, 2);
    }
    part_header("point_lfoot", 1);
    influence(remote ? 1 : 0, remote ? glm::vec2(0, -.125f) : glm::vec2(.25f, 0), 0);
    part_header("point_rfoot", 1);
    influence(remote ? 2 : 0, remote ? glm::vec2(0, -.125f) : glm::vec2(-.25f, 0), 0);
    part_header("point_board_triangle", 1);
    influence(remote ? 1 : 0, remote ? glm::vec2(0) : glm::vec2(-.25f, -.25f), 0);
    skin.name("SIGN"); skin.name("SIGN");
    save("rig.skn", skin.data);

    Binary shadow;
    shadow.word(1); shadow.word(16); shadow.word(16);
    shadow.data.append(16 * 16, static_cast<char>(255));
    save("shade.bin", shadow.data);
}

class VertexPictures final : public render::IRenderer {
    [[noreturn]] static void unexpected() { throw std::runtime_error("Unexpected rider renderer call"); }
public:
    render::MeshHandle createMesh(const render::MeshDesc& desc) override {
        vertices.emplace_back(desc.vertices.begin(), desc.vertices.end());
        return static_cast<render::MeshHandle>(vertices.size());
    }
    void updateMesh(render::MeshHandle mesh, std::span<const render::Vertex> points,
                    std::span<const std::uint32_t>) override {
        vertices.at(mesh - 1).assign(points.begin(), points.end());
    }
    void draw(const render::DrawItem& item) override { drawn.push_back(item); }
    void destroyMesh(render::MeshHandle mesh) override { vertices.at(mesh - 1).clear(); }
    bool deviceLost() const override { return false; }
    render::Backend backend() const override { unexpected(); }
    const render::Capabilities& capabilities() const override { unexpected(); }
    render::TextureHandle createTexture(const render::TextureDesc&) override { unexpected(); }
    void destroyTexture(render::TextureHandle) override { unexpected(); }
    void updateTexture(render::TextureHandle, std::span<const std::uint8_t>) override { unexpected(); }
    bool beginFrame(const glm::vec4&) override { unexpected(); }
    void setViewport(const render::Rect&) override { unexpected(); }
    void setScene(const render::SceneParams&) override { unexpected(); }
    void setCanvas(glm::vec2, const render::Rect&) override { unexpected(); }
    void sprite(const render::Sprite&) override { unexpected(); }
    void endFrame() override { unexpected(); }
    bool readback(std::vector<std::uint8_t>&, int&, int&) override { unexpected(); }
    void resize(int, int) override { unexpected(); }
    void setVsync(bool) override { unexpected(); }
    render::FrameStats stats() const override { unexpected(); }
    render::RendererProfile profile() const override { unexpected(); }

    std::vector<std::vector<render::Vertex>> vertices;
    std::vector<render::DrawItem> drawn;
};

void review_volume() {
    const Workspace assets(fs::temp_directory_path() / "boarderzone-review-volume");
    write_assets(assets.root);
    const Installation game(assets.root);
    const HeightField grid{16, 16, 2.f, std::vector<float>(256, 1.f)};
    VertexPictures renderer;
    TextureLibrary textures(game, renderer);
    const CourseSource source{game, grid, {}, {}, "day", {}, textures, renderer};
    CourseScene scene;
    scene.lighting.ambient = glm::vec3(.25f);
    scene.lighting.sun.color = glm::vec3(.5f);
    scene.lighting.sun.direction = {0, 1, 0};
    scene.shadow_grid = &grid;
    scene.trail_shadows = read_ground_shadows(game, grid, "shade", scene.warnings);

    const ReplayAnimation pose{};
    PoseSampler rig(game, "rider.txt", pose);
    RiderModel cpu(source, scene, rig, BoardConfig(game, "board.txt"), false, RiderLightOverride::one_time);
    const auto lit = [](const render::Vertex& vertex) { return (vertex.color & 255) >= 160; };
    require(std::ranges::all_of(renderer.vertices.front(), lit), "Live AI bake incorrectly used the shadow volume");

    Trajectory path;
    path.points = {{8,0,8}, {8,0,9}};
    path.orientations.assign(2, glm::mat3(1));
    const std::array poses{pose, pose};
    rig.begin_review(poses);
    const auto draw = [&](unsigned index) {
        const auto& p = path.points[index];
        const ReviewFrame frame{.path = path, .pair = {index, index, 0}, .origin = {p.x,p.y,p.z}};
        cpu.prepare_review(rig, frame, scene);
        renderer.drawn.clear();
        cpu.draw();
        require(renderer.drawn.size() == 2, "Expected the reviewed board and skin");
    };
    draw(0);
    for (const auto& item : renderer.drawn) {
        require(std::ranges::all_of(renderer.vertices.at(item.mesh - 1), [](const auto& vertex) {
                    return vertex.color == 0xff3f3f3fu;
                }), "Opaque AI review did not apply the volume to the board and skin");
    }
    scene.volumetric_shadows = false;
    draw(1);
    for (const auto& item : renderer.drawn)
        require(std::ranges::all_of(renderer.vertices.at(item.mesh - 1), lit), "Volume disable did not restore review sunlight");
    rig.end_review();
}

void remote_display() {
    const Workspace assets(fs::temp_directory_path() / "boarderzone-remote-model");
    write_assets(assets.root, true);
    const Installation game(assets.root);
    const HeightField grid{16, 16, 2.f, std::vector<float>(256, 1.f)};
    VertexPictures renderer;
    TextureLibrary textures(game, renderer);
    const CourseSource source{game, grid, {}, {}, "day", {}, textures, renderer};
    CourseScene scene;
    scene.projection_pixels = 16;
    scene.lighting.ambient = glm::vec3(.25f);
    scene.lighting.sun.color = glm::vec3(0);
    const ReplayAnimation neutral{};
    PoseSampler raw_rig(game, "rider.txt", neutral), display_rig(game, "rider.txt", neutral);
    const BoardConfig board(game, "board.txt");
    RiderModel model(source, scene, display_rig, board, false);
    RemoteRider remote;
    const RecoveryView forward{{8, 0, 0}, {0, 0, 1}};
    constexpr RideBasis identity{1,0,0, 0,1,0, 0,0,1};

    const auto submit = [&](const RiderModel& actor, std::optional<unsigned> slot) {
        renderer.drawn.clear();
        require(actor.draw() == slot, "Wrong submitted remote skin slot");
        require(renderer.drawn.size() == (slot ? 2u : 1u), "Wrong remote draw count");
    };
    const auto require_color = [&](std::uint32_t color) {
        for (const auto& item : renderer.drawn) {
            require(std::ranges::all_of(renderer.vertices.at(item.mesh - 1), [=](const auto& vertex) {
                        return vertex.color == color;
                    }), "Wrong per-vertex remote lighting");
        }
    };

    require(!model.prepare_remote(display_rig, remote, scene), "Cold rider produced display geometry");
    const glm::vec3 start{8, 0, 8};
    remote.receive(10, start, identity, neutral, 0, false, raw_rig);
    remote.observe_for_presentation(forward);
    scene.lighting.cameraPosition = start - glm::vec3(0, 0, 2);
    require(!remote.ready() && model.prepare_remote(display_rig, remote, scene), "First timestamp did not draw");
    submit(model, 0);
    const auto unflipped = renderer.drawn.front().model;
    require(glm::vec3(unflipped[3]) == start, "Unpaired remote drawn at the wrong pose");
    require_color(0xff3f3f3fu);
    for (const auto& item : renderer.drawn)
        require(item.material.depthWrite && item.material.color.a == 1.f, "Remote used ghost opacity");

    ReplayAnimation turned{};
    turned.pose.first.first.phase = 1.f;
    turned.left_leg_adjustment = .25f;
    turned.flip_output_z = true;
    constexpr RideBasis yaw{0,0,1, 0,1,0, -1,0,0};
    remote.receive(15, {8, 0, 10}, yaw, turned, 0, false, raw_rig);
    remote.step();
    remote.observe_for_presentation(forward);
    require(!remote.presented_helpers().flip_output_z &&
                model.prepare_remote(display_rig, remote, scene), "Visible mesh waited for the helper clock");
    submit(model, 0);
    const auto& skin = renderer.drawn.front();
    const auto& first = renderer.vertices.at(skin.mesh - 1).front().position;
    require(std::abs(first.x - .75f) < .0001f && std::abs(first.y - .3125f) < .0001f,
            "Remote did not skin from the latest corrected clip");
    require(glm::vec3(skin.model[3]) == remote.body().position &&
                glm::vec3(skin.model[0]) == -remote.geometry_basis()[2],
            "Remote used unpredicted placement or missed the stance reflection");
    require(glm::distance(glm::vec3(renderer.drawn.back().model[3]), remote.presented_board().position) > .1f,
            "Drawn deck used the held board publication");

    // The viewport's camera can move independently of the cone observer.
    scene.lighting.cameraPosition = start - glm::vec3(0, 0, 30);
    require(model.prepare_remote(display_rig, remote, scene), "Skin cutoff also removed the deck");
    submit(model, std::nullopt);
    scene.lighting.cameraPosition = start - glm::vec3(0, 0, 10);
    scene.lighting.ambient = glm::vec3(.5f);
    require(model.prepare_remote(display_rig, remote, scene), "Far skin did not draw");
    submit(model, 4);
    require_color(0xff7f7f7fu);
    const auto warm_skin = renderer.drawn.front().model;
    const auto warm_deck = renderer.drawn.back().model;

    const glm::vec3 warp{40, 0, 8};
    remote.receive(20, warp, identity, neutral, 1, false, raw_rig);
    remote.observe_for_presentation(forward);
    scene.lighting.cameraPosition = warp - glm::vec3(0, 0, 2);
    scene.lighting.ambient = glm::vec3(.25f);
    require(!remote.has_sample() && model.prepare_remote(display_rig, remote, scene), "Recovery discarded prepared nodes");
    submit(model, 4);
    require(renderer.drawn.front().model == warm_skin && renderer.drawn.back().model == warm_deck,
            "Invalid timestamp moved the prepared body or board");
    require_color(0xff7f7f7fu);

    remote.receive(25, warp, identity, neutral, 1, false, raw_rig);
    require(!remote.ready() && model.prepare_remote(display_rig, remote, scene), "Reacquisition waited for contact readiness");
    submit(model, 0);
    require(glm::vec3(renderer.drawn.front().model[3]) == warp, "First fresh timestamp did not move the cached model");
    require_color(0xff3f3f3fu);
    const auto reacquired_deck = renderer.drawn.back().model;

    scene.player_lit = false;
    RiderModel baked(source, scene, display_rig, board, false);
    scene.lighting.ambient = glm::vec3(.5f);
    require(baked.prepare_remote(display_rig, remote, scene), "Baked remote did not draw");
    submit(baked, 0);
    require_color(0xff3f3f3fu);
    scene.lighting.cameraPosition = warp - glm::vec3(0, 0, 10);
    require(baked.prepare_remote(display_rig, remote, scene), "Baked far skin did not draw");
    submit(baked, 4);
    require_color(0xff3f3f3fu);

    remote.receive(30, {40, 0, 10}, identity, turned, 1, false, raw_rig);
    remote.step();
    remote.observe_for_presentation({{40, 0, 100}, {0, 0, 1}});
    require(!remote.visible_for_presentation() && model.prepare_remote(display_rig, remote, scene),
            "Hidden remote lost its cached display");
    submit(model, 0);
    require(renderer.drawn.back().model == reacquired_deck, "Hidden remote refreshed its prepared board");
    require_color(0xff3f3f3fu);
}
} // namespace

int main() {
    review_volume();
    remote_display();
}
