#include "board_config.hpp"
#include "ground_draw.hpp"
#include "ground_visibility.hpp"
#include "live_ride.hpp"
#include "pose.hpp"
#include "remote_rider.hpp"
#include "review_actor.hpp"
#include "review_recording.hpp"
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
#include <limits>
#include <numbers>
#include <stdexcept>
#include <string>
#include <utility>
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

void write_assets(const fs::path& root, bool remote = false, std::string_view rider_settings = {},
                  std::string_view board_settings = {}) {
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
    std::string rider = remote ? "uniform_scale=.015625;" : "uniform_scale=1;";
    rider += rider_settings;
    save("rider.txt", rider);
    save("bones.txt", R"(
        bone_config { def_skl="rig.skl"; info_skin="rig.skn"; };
        sequence_data {
            seq { handle="canting_down0"; filename="rig.skl"; };
            seq { handle="fall_ground_face"; filename="rig.skl"; };
        };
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
    std::string board = R"(tri_file="tri.txt"; mat_file="mat.txt";)";
    board += board_settings;
    save("board.txt", board);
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
        indices.emplace_back(desc.indices.begin(), desc.indices.end());
        return static_cast<render::MeshHandle>(vertices.size());
    }
    void updateMesh(render::MeshHandle mesh, std::span<const render::Vertex> points,
                    std::span<const std::uint32_t> triangles) override {
        vertices.at(mesh - 1).assign(points.begin(), points.end());
        indices.at(mesh - 1).assign(triangles.begin(), triangles.end());
    }
    void draw(const render::DrawItem& item) override { drawn.push_back(item); }
    void destroyMesh(render::MeshHandle mesh) override { vertices.at(mesh - 1).clear(); }
    bool deviceLost() const override { return false; }
    render::Backend backend() const override { unexpected(); }
    const render::Capabilities& capabilities() const override { unexpected(); }
    render::TextureHandle createTexture(const render::TextureDesc&) override { return ++last_texture; }
    void destroyTexture(render::TextureHandle) override {} // The skins' rest poses.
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

    std::vector<std::vector<render::Vertex>> vertices;
    std::vector<std::vector<std::uint32_t>> indices;
    std::vector<render::DrawItem> drawn;

private:
    render::TextureHandle last_texture = 0;
};

auto submitted_bounds(const VertexPictures& renderer, render::MeshHandle mesh) {
    const auto& vertices = renderer.vertices.at(mesh - 1);
    const auto& indices = renderer.indices.at(mesh - 1);
    glm::vec3 low = vertices.at(indices.front()).position, high = low;
    for (const auto i : indices) {
        low = glm::min(low, vertices.at(i).position);
        high = glm::max(high, vertices.at(i).position);
    }
    return std::pair{low, high};
}

void check_contact_deck(const std::optional<render::DeckOccluder>& occluder, const VertexPictures& renderer) {
    require(occluder.has_value(), "A visible opaque deck has no contact occluder");
    const auto& draw = renderer.drawn.back();
    const auto [low, high] = submitted_bounds(renderer, draw.mesh);
    const auto across = glm::vec3(draw.model * glm::vec4(high.x - low.x, 0, 0, 0));
    const auto along = glm::vec3(draw.model * glm::vec4(0, 0, high.z - low.z, 0));
    const glm::vec2 half_extent(glm::length(across) * .5f, glm::length(along) * .5f);
    const float reach = glm::length(half_extent) + .5f;
    constexpr float tolerance = 1e-5f;
    const auto center = glm::vec3(draw.model * glm::vec4((low + high) * .5f, 1.f));
    require(glm::distance(glm::vec3(occluder->center), center) < tolerance,
            "Contact center differs from the submitted deck");
    require(glm::distance(glm::vec3(occluder->across), glm::normalize(across)) < tolerance &&
                glm::distance(glm::vec3(occluder->along), glm::normalize(along)) < tolerance &&
                glm::distance(glm::vec2(occluder->across.w, occluder->along.w), half_extent) < tolerance &&
                std::abs(occluder->center.w - reach * reach) < tolerance,
            "Contact footprint differs from the submitted deck's axes, dimensions, or influence radius");
}

void replay_preview() {
    const Workspace assets(fs::temp_directory_path() / "boarderzone-replay-preview");
    write_assets(assets.root, true, "board_offset={0,0,.125};");
    std::vector<ReplayAnimation> records(3);
    records[1].pose.first.first.phase = .5f;
    auto& reversed = records.back();
    reversed.pose.first.first.phase = 1.f;
    reversed.left_leg_adjustment = .25f;
    reversed.right_leg_adjustment = -.0625f;
    reversed.flip_output_z = true;

    Binary replay;
    for (auto word : {5, 3, 2, 1, 0, 4}) replay.word(word);
    replay.name("x");
    for (const auto& record : records) {
        replay.word(0); replay.word(0); replay.number(record.pose.first.first.phase);
        replay.data.append(32, '\0'); // Remaining clip leaves and weights.
        for (float value : {24, 15, 51, 1, 0, 0, 0, 1, 0, 0, 0, 1}) replay.number(value);
        replay.number(record.left_leg_adjustment);
        replay.number(record.right_leg_adjustment);
        replay.data.push_back(record.flip_output_z);
        replay.data.append(8, '\0');
    }
    std::ofstream dat(assets.root / "switch.dat", std::ios::binary);
    dat.exceptions(std::ios::badbit | std::ios::failbit);
    dat << replay.data;
    dat.close();

    const Installation game(assets.root);
    VertexPictures preview_renderer, course_renderer;
    TextureLibrary preview_textures(game, preview_renderer), course_textures(game, course_renderer);
    RiderModel preview(game, preview_renderer, preview_textures, "rider.txt", "switch.dat", "board.txt");
    const HeightField grid{16, 16, 2.f, std::vector<float>(256, 1.f)};
    const CourseSource source{game, grid, {}, {}, "day", {}, course_textures, course_renderer};
    CourseScene scene;
    scene.projection_pixels = 16;
    scene.lighting.cameraPosition = {0, 0, -2};
    const glm::vec4 tint{.2f, .4f, .8f, .6f};
    RiderModel course(source, scene, "rider.txt", "board.txt", records, tint);
    Trajectory path;
    path.points.resize(records.size());
    path.orientations.assign(records.size(), glm::mat3(1));

    const auto compare = [&](double time, ReplayPair pair) {
        const auto report = preview.prepare_preview(time);
        require(report && report->pair.current == pair.current && report->pair.next == pair.next &&
                    report->pair.fraction == pair.fraction && report->flip_output_z == records[pair.next].flip_output_z,
                "Preview reported a different pose from the named recorded pair");
        preview_renderer.drawn.clear();
        course_renderer.drawn.clear();
        course.prepare(path, pair, scene, glm::mat4(1), true);
        require(preview.draw() == 0 && course.draw() == 0 &&
                    preview_renderer.drawn.size() == 2 && course_renderer.drawn.size() == 2,
                "Expected the preview and course to submit the highest-detail skin and deck");
        require(!preview.deck_occluder() && !course.deck_occluder(), "A menu preview or ghost cast contact occlusion");
        for (std::size_t i = 0; i < 2; ++i) {
            const auto& actual = preview_renderer.drawn[i];
            const auto& expected = course_renderer.drawn[i];
            require(actual.model == expected.model, "Preview did not apply the course-local body or deck transform");
            require(preview_renderer.indices[actual.mesh - 1] == course_renderer.indices[expected.mesh - 1],
                    "Preview did not reverse the reflected skin's winding");
            const auto& actual_vertices = preview_renderer.vertices[actual.mesh - 1];
            const auto& expected_vertices = course_renderer.vertices[expected.mesh - 1];
            require(std::ranges::equal(actual_vertices, expected_vertices, [](const auto& a, const auto& b) {
                        return a.position == b.position && a.normal == b.normal;
                    }), "Preview skin or deck differs from the corrected course mesh");
        }
    };
    compare(0, {0, 0, 0});
    compare(.005, {0, 1, .5f});  // Interpolate both full trees.
    compare(.015, {1, 2, .5f});  // Switch trees, but still blend the legs.
    const auto crossed = preview_renderer.drawn.front().mesh;
    const auto foot = preview_renderer.vertices[crossed - 1].front().position;
    require(glm::distance(foot, glm::vec3(.875f, .3125f, 0)) < 1e-4f,
            "Preview did not apply the interpolated left leg input to the destination pose");
    compare(9., {2, 2, 0});     // Hold the last declared record.
    compare(.01, {1, 1, 0});   // Seek backward across the reversal.
    compare(.015, {1, 2, .5f});

    const auto original_draw = course_renderer.drawn;
    const auto check_ghost = [&](float scale) {
        course_renderer.drawn.clear();
        require(course.draw_ghost(scale) == 0 && course_renderer.drawn.size() == 2,
                "Enhanced fading lost the ghost body or board");
        for (std::size_t i = 0; i < 2; ++i) {
            const auto& draw = course_renderer.drawn[i];
            const auto& original = original_draw[i];
            require(draw.mesh == original.mesh && draw.model == original.model && !draw.material.depthWrite &&
                        draw.material.color == glm::vec4(glm::vec3(tint), tint.a * scale),
                    "Enhanced fading changed geometry or failed to multiply the original tint alpha");
        }
    };
    check_ghost(.5f);
    check_ghost(.25f);
    course_renderer.drawn.clear();
    course.draw();
    require(course_renderer.drawn.front().material.color == tint && course_renderer.drawn.back().material.color == tint,
            "Enhanced fading leaked into normal ghost submission");

    const ReflectionPass reflection{.texture = 1};
    reflection.submit(course_renderer, original_draw.back(), .25f);
    const auto& overlay = course_renderer.drawn.back();
    require(overlay.material.blend == render::BlendMode::Sum && overlay.material.color == glm::vec4(.25f),
            "Enhanced fading must scale additive reflection RGB, not just alpha");

    RiderModel raw(game, preview_renderer, preview_textures, "rider.txt", "rig.skl", "board.txt");
    preview_renderer.drawn.clear();
    require(!raw.prepare_preview(1) && raw.draw() == 0, "Raw SKL preview reported a recorded pose");
    const auto& skin = preview_renderer.drawn.front();
    require(skin.model == glm::mat4({1, 0, 0, 0}, {0, 0, 1, 0}, {0, -1, 0, 0}, {0, 0, 0, 1}),
            "Raw SKL preview no longer uses the authored viewing axes");
    require(glm::distance(preview_renderer.vertices[skin.mesh - 1].front().position,
                          glm::vec3(1, .3125f, 0)) < 1e-4f, "Raw SKL preview was leg-corrected");
}

void recorded_clearance() {
    const Workspace assets(fs::temp_directory_path() / "boarderzone-recorded-clearance");
    write_assets(assets.root, false, {}, "y_offset=-.17; rotate_z=.35;");
    const Installation game(assets.root);
    const HeightField grid{16, 16, 2.f, std::vector<float>(256)};
    VertexPictures renderer;
    TextureLibrary textures(game, renderer);
    const CourseSource source{game, grid, {}, {}, "day", {}, textures, renderer};
    CourseScene scene;
    const glm::vec3 eye{16, -3, 10};
    scene.lighting.cameraPosition = eye;

    ReplayAnimation upright{};
    upright.pose.second.first.index = 19; // An inactive fall leaf is not part of the pose.
    auto fallen = upright;
    fallen.pose.second_weight = .25f;
    const std::vector records{upright, upright, fallen};
    RiderModel primary(source, scene, "rider.txt", "board.txt", records, glm::vec4(1));
    const ReplayPair exact{0, 0, 0};
    Trajectory path;
    path.points.assign(records.size(), {16, 0, 16});
    path.orientations.assign(records.size(), glm::mat3(1));
    path.no_contact.assign(records.size(), 0);
    glm::mat4 placement(1);
    placement[3] = {16, 0, 16, 1};
    const auto draw = [&](const RiderModel& rider) {
        renderer.drawn.clear();
        require(rider.draw() == 0 && renderer.drawn.size() == 2, "Expected the rider skin and deck");
        return std::array{renderer.drawn[0].model, renderer.drawn[1].model};
    };

    require(!primary.deck_occluder(), "An unprepared board cast contact occlusion");
    primary.prepare(path, exact, scene, placement);
    const auto baseline_contact = primary.deck_occluder();
    const auto baseline = draw(primary);
    check_contact_deck(baseline_contact, renderer);
    require(glm::distance(glm::vec3(baseline_contact->center), glm::vec3(baseline[1][3])) > .1f,
            "The fixture must distinguish the board mesh center from its attachment");
    const auto& deck = renderer.vertices.at(renderer.drawn.back().mesh - 1);
    float lowest = -std::numeric_limits<float>::infinity();
    for (const auto& vertex : deck)
        lowest = std::max(lowest, (baseline[1] * glm::vec4(vertex.position, 1)).y);

    GroundDraw ground;
    scene.display_ground = &ground;
    scene.ground_surface.step = 2.5f; // A flat visible lattice, with no two-unit seam sampling.
    constexpr float penetration = .02f;
    glm::mat4 view(1), clip(1);
    view[1][1] = view[2][2] = -1;
    clip[0][0] = clip[1][1] = clip[2][2] = .01f;
    const GroundVisibility visibility(64, {}, eye, view, glm::mat4(1));
    const auto prepare_ground = [&](float height) {
        scene.ground_surface.levels[0] = {
            16, 16, std::vector<GroundPoint>(17 * 17, {height, {0, -1, 0}, 0xffffffff, {0, 0, 255, 0}}), {}
        };
        ground.prepare(renderer, scene, visibility, eye, clip);
    };
    prepare_ground(lowest - penetration);

    const auto expect_lift = [&](const RiderModel& rider) {
        const auto contact = rider.deck_occluder();
        auto corrected = draw(rider);
        check_contact_deck(contact, renderer);
        for (auto& model : corrected) model[3].y += penetration;
        require(glm::distance(corrected[0][3], baseline[0][3]) < 1e-5f &&
                    glm::distance(corrected[1][3], baseline[1][3]) < 1e-5f &&
                    rider.display_origin() == glm::vec3(placement[3]),
                "Grounded clearance did not lift the submitted skin and deck without moving the actor");
    };
    primary.prepare(path, exact, scene, placement);
    expect_lift(primary); // The option was enabled without changing pose or placement.

    constexpr float settle = .01f;
    require(primary.deck_occluder().has_value(), "No contact occluder before settling");
    primary.set_powder_settle(settle);
    auto settled = draw(primary); // Do not reuse the contact query made before settling.
    for (auto& model : settled) model[3].y += penetration - settle;
    require(glm::distance(settled[0][3], baseline[0][3]) < 1e-5f &&
                glm::distance(settled[1][3], baseline[1][3]) < 1e-5f,
            "A queried pose retained the old powder settle");
    const auto contact = primary.deck_occluder();
    const auto settled_draw = draw(primary);
    check_contact_deck(contact, renderer);
    require(draw(primary) == settled_draw, "Repeated draws changed deck clearance or powder settle");
    require(primary.deck_occluder().has_value(), "No contact occluder before fading");
    renderer.drawn.clear();
    primary.draw_ghost(.5f);
    require(renderer.drawn.size() == 2 && renderer.drawn.back().model == baseline[1],
            "A faded draw consumed an opaque board's vertical correction");
    require(draw(primary) == settled_draw, "A faded draw changed the next opaque submission");
    primary.set_powder_settle(0.f);

    // A skipped submission can carry over a rendered pose while terrain is rebuilt.
    require(primary.deck_occluder().has_value(), "No contact occluder before rebuilding the terrain");
    prepare_ground(lowest + penetration);
    require(draw(primary) == baseline, "A skipped draw reused clearance from the previous terrain");
    prepare_ground(lowest - penetration);
    expect_lift(primary);

    require(primary.deck_occluder().has_value(), "No contact occluder before losing contact");
    path.no_contact[0] = 1;
    primary.prepare(path, exact, scene, placement);
    require(draw(primary) == baseline, "A cached pose retained clearance after losing contact");
    path.no_contact[0] = 0;
    path.no_contact[1] = 1;
    primary.prepare(path, {0, 1, 0}, scene, placement);
    require(draw(primary) == baseline, "Clearance crossed into an airborne destination pose");
    path.no_contact[1] = 0;
    primary.prepare(path, {2, 2, 0}, scene, placement);
    require(draw(primary) == baseline, "Clearance lifted a recorded fall blend");

    path.points[1].z += 5;
    primary.prepare(path, exact, scene, placement);
    require(draw(primary) == baseline, "Clearance crossed a recovery cut at an exact recorded tick");
    path.points[1].z -= 5;
    path.points[0] = {0, 0, 0};
    primary.prepare(path, exact, scene, placement);
    require(draw(primary) == baseline, "Clearance accepted a legacy invalid sample");
    path.points[0] = {16, 0, 16};
    primary.prepare(path, exact, scene, placement);
    expect_lift(primary);

    require(primary.deck_occluder().has_value(), "No contact occluder before moving the cached pose");
    auto raised = placement;
    raised[3].y -= .03f;
    primary.prepare(path, exact, scene, raised);
    auto expected_raised = baseline;
    for (auto& model : expected_raised) model[3].y -= .03f;
    require(draw(primary) == expected_raised, "Clearance reused the lift after a placement-only change");

    scene.display_ground = nullptr;
    auto scaled = placement;
    scaled[0] *= 1.5f;
    scaled[2] *= .75f;
    primary.prepare(path, exact, scene, scaled);
    const auto scaled_contact = primary.deck_occluder();
    draw(primary);
    check_contact_deck(scaled_contact, renderer);
    scaled[1] = scaled[0];
    primary.prepare(path, exact, scene, scaled);
    require(!primary.deck_occluder(), "A singular board transform cast contact occlusion");
    scene.display_ground = &ground;

    RiderModel ghost(source, scene, "rider.txt", "board.txt", records, glm::vec4(1, 1, 1, .5f));
    ghost.prepare(path, exact, scene, placement);
    require(draw(ghost) == baseline, "Clearance moved a translucent comparison rider");
    require(!ghost.deck_occluder(), "A translucent comparison rider cast contact occlusion");

    PoseSampler rig(game, "rider.txt", upright);
    RiderModel review(source, scene, rig, BoardConfig(game, "board.txt"), false);
    rig.begin_review(records);
    ReviewFrame frame{.path = path, .pair = exact};
    review.prepare_review(rig, frame, scene);
    expect_lift(review);
    frame.pair = {0, 1, -.25f};
    review.prepare_review(rig, frame, scene);
    require(draw(review) == baseline, "Clearance accepted a redirected review segment");
    frame.pair = exact;
    review.prepare_review(rig, frame, scene);
    expect_lift(review);
    scene.display_ground = nullptr;
    review.prepare_review(rig, frame, scene);
    require(draw(review) == baseline, "Disabling the option left a cached review lift");
    rig.end_review();
}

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

    // A legacy secondary redirected to its last segment keeps a signed
    // weight. Geometry and the visible animation round it differently.
    path.points.resize(19, {4096, 0, 8});
    path.points.back().x = 4096.0625f;
    path.orientations.assign(path.points.size(), glm::mat3(1));
    const std::array<ReplayAnimation, 19> redirected_poses{};
    rig.begin_review(redirected_poses);
    constexpr float cursor = 0x1.000012p+0f;
    const ReviewFrame redirected{
        .path = path, .pair = {17, 18, float(double(cursor) - 17)}, .cursor = cursor,
        .origin = {4094.99609375f, 0, 8},
    };
    cpu.prepare_review(rig, redirected, scene);
    renderer.drawn.clear();
    cpu.draw();
    require(renderer.drawn.size() == 2 && renderer.drawn.front().model[3].x == 4095.00390625f,
            "The reviewed rider drew at the Geometry origin instead of the animation origin");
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
        const auto contact = actor.deck_occluder();
        renderer.drawn.clear();
        require(actor.draw() == slot, "Wrong submitted remote skin slot");
        require(renderer.drawn.size() == (slot ? 2u : 1u), "Wrong remote draw count");
        check_contact_deck(contact, renderer);
    };
    const auto require_color = [&](std::uint32_t color) {
        for (const auto& item : renderer.drawn) {
            require(std::ranges::all_of(renderer.vertices.at(item.mesh - 1), [=](const auto& vertex) {
                        return vertex.color == color;
                    }), "Wrong per-vertex remote lighting");
        }
    };

    require(!model.prepare_remote(display_rig, remote, scene), "Cold rider produced display geometry");
    require(!model.deck_occluder(), "Cold remote rider cast contact occlusion");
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

    // This viewport scale gives slot 0 a switch distance of exactly 8
    // for the fixture's padded sqrt(.5) radius and two-pixel target.
    scene.projection_pixels = 0x1.974a18p+4f;
    scene.lighting.cameraPosition = {8, 0, -0x1.2p-21f};
    require(model.prepare_remote(display_rig, remote, scene), "Remote did not prepare at the skin boundary");
    submit(model, 0);
    scene.lighting.cameraPosition.z = -0x1.8p-21f;
    require(model.prepare_remote(display_rig, remote, scene), "Remote did not prepare beyond the skin boundary");
    submit(model, 4);
    scene.projection_pixels = 16;
    scene.lighting.cameraPosition = start - glm::vec3(0, 0, 2);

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

    require(model.deck_occluder().has_value(), "No contact occluder on the held remote pose");
    remote.receive(25, warp, identity, neutral, 1, false, raw_rig);
    require(!remote.ready() && model.prepare_remote(display_rig, remote, scene), "Reacquisition waited for contact readiness");
    renderer.drawn.clear();
    require(model.draw() == 0 && renderer.drawn.size() == 2, "Wrong reacquired remote display");
    require(glm::vec3(renderer.drawn.front().model[3]) == warp, "First fresh timestamp did not move the cached model");
    check_contact_deck(model.deck_occluder(), renderer);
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
struct DrawDifference {
    float skin = 0, transform = 0, deck_center = 0;
};

DrawDifference compare_live_draw(const VertexPictures& live, render::MeshHandle live_deck,
                                 const VertexPictures& review, render::MeshHandle review_deck) {
    require(live.drawn.size() == review.drawn.size(), "Live skin/deck material draw count differs from review");
    const auto center = [](const VertexPictures& pictures, render::MeshHandle mesh) {
        const auto [low, high] = submitted_bounds(pictures, mesh);
        return glm::vec4((low + high) * .5f, 1.f);
    };
    const auto live_center = center(live, live_deck), review_center = center(review, review_deck);
    const auto measure = [](float& maximum, const auto& a, const auto& b) {
        const auto difference = glm::distance(a, b);
        require(std::isfinite(difference), "Non-finite position in a submitted live or reviewed mesh");
        maximum = std::max(maximum, difference);
    };
    DrawDifference difference;
    bool skin_seen = false, deck_seen = false;
    for (std::size_t i = 0; i < live.drawn.size(); ++i) {
        const auto& a = live.drawn[i];
        const auto& b = review.drawn[i];
        const bool deck = a.mesh == live_deck;
        require(deck == (b.mesh == review_deck) && a.indexCount == b.indexCount && a.indexCount != 0,
                "Expected corresponding live and reviewed skin/deck draw ranges");
        for (int col = 0; col < 4; ++col) measure(difference.transform, a.model[col], b.model[col]);
        if (deck) {
            deck_seen = true;
            measure(difference.deck_center, a.model * live_center, b.model * review_center);
        } else {
            skin_seen = true;
            const auto& a_indices = live.indices.at(a.mesh - 1);
            const auto& b_indices = review.indices.at(b.mesh - 1);
            const auto& a_vertices = live.vertices.at(a.mesh - 1);
            const auto& b_vertices = review.vertices.at(b.mesh - 1);
            for (unsigned j = 0; j < a.indexCount; ++j)
                measure(difference.skin, a_vertices.at(a_indices.at(a.firstIndex + j)).position,
                        b_vertices.at(b_indices.at(b.firstIndex + j)).position);
        }
    }
    require(skin_seen && deck_seen, "The actor did not submit both a skin and its deck");
    return difference;
}

void installed_live_draw(const fs::path& root) {
    constexpr auto course = "data/levels/village/tracks/easy/resource_config.txt";
    constexpr auto akiko = "data/characters/akiko/plrcnf.txt";
    constexpr auto board = "data/boards/board_1/boardcnf.txt";
    const Installation game(root);
    LiveRide ride(game, course, akiko, board, "night");
    ride.enable_review();
    ride.step({.left = true});

    VertexPictures live, review;
    TextureLibrary live_textures(game, live), review_textures(game, review);
    const CourseSource live_source{game, ride.terrain(), {}, course, "night", {}, live_textures, live};
    const CourseSource review_source{game, ride.terrain(), {}, course, "night", {}, review_textures, review};
    CourseScene scene;
    scene.projection_pixels = 600;
    PoseSampler review_rig(game, akiko, ride.review().poses.back());
    RiderModel actor(live_source, scene, ride.sampler(), ride.board_config(), false);
    RiderModel expected(review_source, scene, review_rig, ride.board_config(), false);
    // The deck is uploaded at construction; the skin is uploaded on its first use.
    const auto live_deck = render::MeshHandle(live.vertices.size()), review_deck = render::MeshHandle(review.vertices.size());

    constexpr float tolerance = 1e-4f;
    bool moved = false, changed_basis = false, changed_clip = false, changed_legs = false;
    const auto check = [&](bool first_poll) {
        const auto& recording = ride.review();
        require(first_poll ? recording.poses.size() == 1 : recording.poses.size() >= 2,
                "Expected live review captures for the current attempt");
        const auto latest = recording.poses.size() - 1, prior = first_poll ? latest : latest - 1;
        const auto a = recording.path.points[prior], b = recording.path.points[latest];
        const glm::vec3 latest_origin(b.x, b.y, b.z);
        if (!first_poll && glm::distance(latest_origin, glm::vec3(a.x, a.y, a.z)) < .01f) return;
        moved |= !first_poll;
        const auto a_basis = recording.path.orientations[prior], b_basis = recording.path.orientations[latest];
        for (int col = 0; col < 3; ++col)
            changed_basis |= glm::distance(a_basis[col], b_basis[col]) > tolerance;

        // Zero-weight review uses the prior corrected XYZ and legs, but
        // the latest basis, clip and stance. It never queries the live draw state.
        const Trajectory path{.points = {a, b}, .orientations = {a_basis, b_basis}};
        const ReviewFrame frame{.path = path, .pair = {0, first_poll ? 0u : 1u, 0}};
        std::array poses{recording.poses[prior], recording.poses[latest]};
        scene.lighting.cameraPosition = latest_origin + glm::vec3(0, -2, -4);
        live.drawn.clear();
        actor.prepare(ride, scene);
        actor.draw();
        const auto compare = [&] {
            review_rig.begin_review(poses);
            expected.prepare_review(review_rig, frame, scene);
            review.drawn.clear();
            expected.draw();
            review_rig.end_review();
            return compare_live_draw(live, live_deck, review, review_deck);
        };
        const auto match = compare();
        require(match.skin < tolerance && match.transform < tolerance && match.deck_center < tolerance,
                "Live skin or deck did not draw with prior placement/legs and latest basis/clip");

        // Check that the fixture can distinguish the two directions of a
        // phase error, not just two different captures of the same shape.
        if (!first_poll && !changed_clip) {
            const auto saved = poses[1];
            poses[1].pose = poses[0].pose;
            poses[1].flip_output_z = poses[0].flip_output_z;
            changed_clip = compare().skin > 2 * tolerance;
            poses[1] = saved;
        }
        if (!first_poll && !changed_legs &&
            (poses[0].left_leg_adjustment != poses[1].left_leg_adjustment ||
             poses[0].right_leg_adjustment != poses[1].right_leg_adjustment)) {
            poses[0].left_leg_adjustment = poses[1].left_leg_adjustment;
            poses[0].right_leg_adjustment = poses[1].right_leg_adjustment;
            const auto wrong_legs = compare();
            changed_legs = wrong_legs.skin > 2 * tolerance && wrong_legs.deck_center > 2 * tolerance;
        }
    };

    check(true);
    for (unsigned tick = 1; tick < 520; ++tick) {
        ride.step({.left = tick >= 400 && tick < 466, .forward = tick >= 340 && tick < 440});
        check(false);
        if (tick >= 410 && changed_basis && changed_clip && changed_legs) break;
    }
    require(moved && changed_basis && changed_clip && changed_legs,
            "The live draw fixture must distinguish moving placement, latest basis/clip, and prior skin/deck legs");
    ride.restart();
    ride.step({.right = true});
    check(true);
}
} // namespace

int main(int argc, char** argv) {
    replay_preview();
    recorded_clearance();
    review_volume();
    remote_display();
    for (int i = 1; i < argc; ++i) installed_live_draw(argv[i]);
}
