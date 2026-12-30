#include "shadow_projection.hpp"
#include "installation.hpp"
#include "live_ride.hpp"
#include "pose.hpp"
#include "recorded_rig.hpp"
#include "remote_rider.hpp"
#include "replay_clock.hpp"
#include "ride_legs.hpp"
#include "ride_objects.hpp"
#include "rider_shadow.hpp"
#include "rival_pilot.hpp"
#include "trajectory.hpp"
#include "workspace.hpp"

#include <bit>
#include <cmath>
#include <fstream>
#include <iostream>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <vector>

namespace {
using namespace boarder;
using Board = std::array<glm::vec3, 4>;
constexpr float sunlight = std::numeric_limits<float>::max();
const HeightField flat{16, 16, 2, std::vector<float>(16 * 16, 0.f)};

void check(bool ok, const char* reason) {
    if (!ok) throw std::logic_error(reason);
}

void position(glm::vec3 actual, glm::vec3 expected) {
    check(std::abs(actual.x - expected.x) < .0001f && std::abs(actual.y - expected.y) < .0001f &&
          std::abs(actual.z - expected.z) < .0001f, "Wrong projected world corner");
}

void marker_links() {
    const ShadowMarker markers[]{
        {"arm", "hand", 2}, {"hand", "", 1}, {"back", "back", 3},
        {"leg", "foot", 4}, {"hand", "hand", .5f}, {"", "", 0},
    };
    const auto links = resolve_shadow_links(markers);
    check(links.size() == 2, "Missing, empty or self-only attachments created a shadow strip");
    check(links[0].from == 0 && links[0].to == 4 && links[0].from_radius == 2 && links[0].to_radius == .5f,
          "A duplicate marker did not use the last matching point and its radius");
    check(links[1].from == 4 && links[1].to == 1 && links[1].to_radius == 1,
          "A marker linking to its own name should select the last other point");
}

void distance_bands() {
    const float limits[]{25, 100, 625};
    check(shadow_distance_band({3, 4, 0}, {}, limits) == 0, "Exact shadow distance dropped the near model");
    check(shadow_distance_band({5, 0, 0}, {-2e-7f, 0, 0}, limits) == 1,
          "Rounding the coordinate difference hid a shadow distance change");
    check(shadow_distance_band({5, 0, 0}, {-5e-8f, 0, 0}, limits) == 0,
          "Compared an unrounded squared distance instead of the stored value");
    check(shadow_distance_band({0, 0, 26}, {}, limits) == 3, "Far shadow lost the last observer band");
}

void board_offsets() {
    const BoardFrame frame{{1024, 5, 2048}, {1,0,0, 0,1,0, 0,0,1}};
    const auto deck = board_shadow_offsets(frame, {.1f, .2f}, {1024, 4, 2048});
    constexpr float x = .0999755859375f, z = .199951171875f;
    check(deck == Board{{{-x, 1, z}, {x, 1, z}, {x, 1, -z}, {-x, 1, -z}}},
          "Board shadow lost the stored world-corner precision or perimeter order");
    const BoardFrame turned{{0, 1, 0}, {0,0,1, 0,1,0, -1,0,0}};
    const auto rotated = board_shadow_offsets(turned, {2, 3}, {0, 1, 0});
    check(rotated[0] == glm::vec3(3, 0, 2) && rotated[2] == glm::vec3(-3, 0, -2),
          "Board offsets did not follow the physical side and forward axes");
}

void recorded_placement() {
    Trajectory path;
    path.points = {{8, 1, 8}, {12, 1, 12}};
    path.orientations = {glm::mat3(1), {{0,0,-1}, {0,1,0}, {1,0,0}}};
    const auto placement = ShadowPlacement::recorded(path, replay_pair(path.points.size(), .5));
    const BoardFrame contact{{13, 1, 12}, {1,0,0, 0,1,0, 0,0,1}};
    glm::vec3 markers[]{{0, 0, 0}, {2, 0, 0}};
    const auto board = placement.place(markers, contact, {1, 2});
    const ShadowLight sun{{10, -999, 10}, {0, -1, 0}, {1, 1, 1}, sunlight, 0};
    const ShadowLink links[]{{0, 1, 0, 0}};
    ShadowCorner corners[8];
    check(project_shadow(flat, sun, placement, markers, links, board, corners) == 8,
          "Recorded caster lost body or board projection");
    const float reach = std::sqrt(2.f);
    position(corners[0].position, {10, -.15f, 10});
    position(corners[2].position, {10 + reach, -.15f, 10 - reach});
    // The interpolated root and the destination record are two units apart on both
    // axes, but the board's stored contact corners must stay rooted at (13, 12).
    position(corners[4].position, {12, -.15f, 14});
    position(corners[6].position, {14, -.15f, 10});
}

void recorded_caster_cadence() {
    Trajectory path;
    for (unsigned i = 0; i < 12; ++i) {
        path.points.push_back({4.f + i, 1, 16});
        path.orientations.emplace_back(1);
    }
    const ShadowLink links[]{{0, 1, 0, 0}};
    const auto check_caster = [&](double sample, unsigned period, float marker_x, float deck_x) {
        const auto count = path.points.size();
        const auto published = RecordedRig::after(count, std::size_t(sample), period);
        const auto caster = ShadowPlacement::recorded(path, replay_pair(count, sample));
        // Each authored rig frame offsets the body and all three board
        // helpers, while the placement record translates the whole board.
        const float x = .25f * published.helpers.value();
        const auto& p = path.points[published.placement.value()];
        RideBody body{};
        body.position = {p.x, p.y, p.z};
        body.rotation = {1,0,0, 0,1,0, 0,0,1};
        RideLegPose feet{};
        feet.left_helper = {x, 0, 1};
        feet.right_helper = {x, 0, -1};
        feet.triangle = {x + 1, 0, -1};
        const auto contact = board_frame(body, feet, {}, false);
        glm::vec3 markers[]{{x, 0, 0}, {x + 1, 0, 0}};
        const auto deck = caster.place(markers, contact, {1, 2});
        const ShadowLight sun{caster.origin + glm::vec3(0, -1000, 0), {0, -1, 0}, {1, 1, 1}, sunlight, 0};
        ShadowCorner corners[8];
        check(project_shadow(flat, sun, caster, markers, links, deck, corners) == 8,
              "Held markers or moving board lost their shadow");
        position(corners[0].position, {marker_x, -.15f, 16});
        position(corners[4].position, {deck_x, -.15f, 18});
    };
    // At tick 6 the published record advances to 7, but the contact feet and
    // body points still use record 5 when seen from outside the rider.
    check_caster(5.5, 4, 10.75f, 9.25f);
    check_caster(6.5, 4, 11.75f, 11.25f);
    // FPS still projects the shadow, holding record 1 until tick 10.
    check_caster(6.5, 10, 10.75f, 10.25f);
    check_caster(10, 10, 16.75f, 16.75f);
}

void make_shadow_rig(const fs::path& root) {
    const auto save = [&](std::string_view path, std::string_view bytes) {
        const auto file = root / path;
        fs::create_directories(file.parent_path());
        std::ofstream output(file, std::ios::binary);
        output.exceptions(std::ios::badbit | std::ios::failbit);
        output << bytes;
    };
    save("data/general/system_classes.txt", "resource_handler { object_default_x_angle=0; };");
    save("data/general/observer_config.txt", "lod_distance1=5;");
    save("data/characters/player_types.txt", R"(
        player { player_config_file="rider.txt"; bone_config_file="bones.txt"; mesh_config_file="skin.txt"; };
    )");
    save("rider.txt", R"(uniform_scale=.015625; shadow_file="caster";)");
    save("skin.txt", R"(skin { skin_file="feet.skn"; skin_name="boots"; };)");
    save("bones.txt", R"(
        bone_config { def_skl="legs.skl"; info_skin="feet.skn"; };
        sequence_data { seq { handle="canting_down0"; filename="legs.skl"; }; };
        info_skin {
            skin_point { handle="point_lfoot"; };
            skin_point { handle="point_rfoot"; };
            skin_point { handle="point_board_triangle"; };
        };
    )");
    save("caster_lod0.txt", R"(
        Bonemesh { max_shadows=2; };
        Point { name="point_lfoot"; attach_name="point_rfoot"; radius=0; };
        Point { name="point_rfoot"; radius=0; };
    )");

    std::string asset;
    const auto word = [&](std::uint32_t value) {
        for (unsigned i = 0; i < 4; ++i) asset.push_back(static_cast<char>(value >> (8 * i)));
    };
    const auto number = [&](float value) { word(std::bit_cast<std::uint32_t>(value)); };
    const auto name = [&](std::string_view value) { asset += value; asset.push_back('\0'); };
    const auto finish = [&](std::string_view path) {
        name("SIGN");
        name("SIGN");
        save(path, asset);
        asset.clear();
    };
    name("BONE"); word(7); number(1.f);
    const auto track = [&](std::string_view bone, std::string_view parent, bool is_root, float x, float y) {
        name("SIGN"); name(bone); name(parent); word(2); word(is_root);
        for (const auto t : {0.f, 1.f}) {
            number(t); number(0); number(0);
            number(is_root ? t * (-1.5f * std::numbers::pi_v<float>) : 0);
            number(x); number(y); number(0);
        }
    };
    track("root", "scene", true, 0, 0);
    track("Bip01 L Thigh", "root", false, 20, 0);
    track("Bip01 L Calf", "Bip01 L Thigh", false, 24, -32);
    track("Bip01 L Foot", "Bip01 L Calf", false, -24, -32);
    track("Bip01 R Thigh", "root", false, -20, 0);
    track("Bip01 R Calf", "Bip01 R Thigh", false, 24, -32);
    track("Bip01 R Foot", "Bip01 R Calf", false, -24, -32);
    finish("legs.skl");

    name("SKIN"); word(4); word(2);
    word(0); name("Bip01 L Foot");
    word(1); name("Bip01 R Foot");
    const auto influence = [&](unsigned bone, float y, unsigned vertex) {
        word(bone); number(0); number(y); number(0); number(1); word(vertex);
    };
    name("SIGN"); name("boots"); word(2);
    influence(0, 0, 0); influence(1, 0, 1);
    const auto point = [&](std::string_view label, unsigned bone, float y) {
        name("SIGN"); name(label); word(1); influence(bone, y, 0);
    };
    point("point_lfoot", 0, -8);
    point("point_rfoot", 1, -8);
    point("point_board_triangle", 0, 0);
    finish("feet.skn");
}

class ShadowPictures final : public render::IRenderer {
    [[noreturn]] static void unexpected() { throw std::logic_error("Unexpected rider shadow renderer call"); }
public:
    render::MeshHandle createMesh(const render::MeshDesc&) override { return 1; }
    void updateMesh(render::MeshHandle, std::span<const render::Vertex> points,
                    std::span<const std::uint32_t>) override {
        ++uploads;
        vertices.assign(points.begin(), points.end());
    }
    void draw(const render::DrawItem& item) override { ++draws; submitted += item.indexCount; }
    void destroyMesh(render::MeshHandle) override { unexpected(); }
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
    void endFrame(hr::render::FrameSync) override { unexpected(); }
    bool readback(std::vector<std::uint8_t>&, int&, int&) override { unexpected(); }
    void resize(int, int) override { unexpected(); }
    void setVsync(bool) override { unexpected(); }
    render::FrameStats stats() const override { unexpected(); }
    render::RendererProfile profile() const override { unexpected(); }

    std::vector<render::Vertex> vertices;
    unsigned uploads = 0, draws = 0, submitted = 0;
};

void remote_caster() {
    const Workspace assets(fs::temp_directory_path() / "boarderzone-remote-shadow");
    make_shadow_rig(assets.root);
    const Installation game(assets.root);
    ReplayAnimation neutral{};
    PoseSampler rig(game, "rider.txt", neutral);
    ShadowPictures renderer;
    TextureLibrary textures(game, renderer);
    const CourseSource source{game, flat, {}, {}, "day",
        parse_settings("course.txt", "Light_Class { sun_shadow_color={1,1,1}; };"), textures, renderer};
    CourseScene scene;
    scene.enable_texturing = false;
    scene.lighting.shadows = false; // Start with projected sun, then enable the moving map.
    scene.lighting.sun.direction = {0, 1, 0};
    scene.lamps.push_back({{{16, -12, 16}, {.25f, .5f, .75f}, 30}, 16});
    constexpr LampGrid::Lamp lamp_grid[]{{16, 16, 30}};
    constexpr glm::vec2 half_extent{.25f, .5f};
    constexpr RideBasis turn{0,0,1, 0,1,0, -1,0,0};
    const RecoveryView toward{{16, 3, 0}}, away{{16, 3, 48}};
    RiderShadow shadow;
    shadow.load(source, scene, rig, half_extent);
    RemoteRider remote;
    remote.prime_presentation(rig);

    const auto receive = [&](unsigned tick, float x, unsigned generation, const ReplayAnimation& pose,
                             const RecoveryView& observer) {
        const bool before = remote.visible_for_presentation();
        remote.receive(tick, {x, 3, 16}, turn, pose, generation, false, rig);
        remote.step();
        remote.observe_for_presentation(observer);
        const bool after = remote.visible_for_presentation();
        if (before != after) shadow.observe_remote_visibility(after);
    };
    const auto paint = [&](unsigned quads, const char* reason) {
        shadow.prepare_remote(scene, toward.eye, rig, remote);
        renderer.draws = renderer.submitted = 0;
        shadow.draw();
        check(shadow.quads() == quads && renderer.draws == (quads ? 1u : 0u) &&
                  renderer.submitted == quads * 6, reason);
    };
    paint(0, "The cold cone latch alone must not create a shadow");
    check(renderer.uploads == 0, "A cold shadow overwrote its not-yet-published mesh");
    receive(10, 14, 0, neutral, toward);
    paint(2, "One valid timestamp must project the rider and published board");

    ReplayAnimation next{};
    next.pose.first.first.phase = 1;
    next.flip_output_z = true;
    next.left_leg_adjustment = .25f;
    next.right_leg_adjustment = -.06f;
    receive(20, 18, 0, next, toward);
    rig.set_live_pose(remote.accepted_animation());
    paint(2, "The projected body strip disappeared when the display pose changed");
    const auto ground = [](glm::vec3 point) { return glm::vec3(point.x, -.15f, point.z); };
    const auto& deck = remote.presented_board();
    const auto& m = deck.rotation;
    const auto board_corner = deck.position - half_extent.x * glm::vec3(m[0], m[3], m[6]) +
                                              half_extent.y * glm::vec3(m[2], m[5], m[8]);
    const std::array point_ids{rig.info_point("point_lfoot"), rig.info_point("point_rfoot")};
    std::array<glm::vec3, 2> held;
    rig.info_points(point_ids, held, neutral);
    position(renderer.vertices.at(0).position, ground(remote.body().position + remote.geometry_basis() * held[0]));
    position(renderer.vertices.at(2).position, ground(remote.body().position + remote.geometry_basis() * held[1]));
    position(renderer.vertices.at(4).position, ground(board_corner));

    scene.lamp_grid = LampGrid(lamp_grid);
    scene.lighting.shadows = true;
    paint(2, "The moving sun map must replace sunlight but retain both lamp quads");
    check(renderer.vertices.front().color != 0xffffffffu, "Moving sunlight suppressed the lamp instead of the sun");

    const auto last_corner = renderer.vertices.front().position;
    const auto last_uploads = renderer.uploads;
    receive(30, 21, 1, neutral, toward);
    paint(2, "Invalidating the newest timestamp must retain the warm visible mesh");
    check(renderer.uploads == last_uploads, "Timestamp reset reprojected the old mesh at the warped origin");
    position(renderer.vertices.front().position, last_corner);

    receive(31, 20, 1, neutral, toward);
    paint(2, "The first post-reset timestamp did not restore ordinary lamp projection");
    receive(32, 20, 1, neutral, away); // Hide occurs without a paint before the next reset.
    const auto uploads_before_hide = renderer.uploads;
    receive(33, 22, 2, neutral, away);
    paint(0, "A recovery between paints resurrected the shadow hidden by the cone edge");
    check(renderer.uploads == uploads_before_hide, "Hidden invalidation uploaded a replacement shadow mesh");

    receive(34, 22, 2, neutral, away);
    check(!remote.visible_for_presentation(), "The fixture unexpectedly restored the opaque caster");
    paint(4, "The hidden model must leave both the projected sun fallback and lamp quads after a reset");
    check(renderer.vertices.front().color == 0xffffffffu, "The fallback did not submit the authored sun first");
}

void rival_warp_caster() {
    const Workspace assets(fs::temp_directory_path() / "boarderzone-rival-shadow");
    make_shadow_rig(assets.root);
    const Installation game(assets.root);
    ReplayAnimation pose{};
    PoseSampler rig(game, "rider.txt", pose);
    ShadowPictures renderer;
    TextureLibrary textures(game, renderer);
    const CourseSource source{game, flat, {}, {}, "day",
        parse_settings("course.txt", "Light_Class { sun_shadow_color={1,1,1}; };"), textures, renderer};
    CourseScene scene;
    scene.enable_texturing = false;
    scene.lighting.shadows = true;
    scene.lighting.sun.direction = {0, 1, 0};
    RiderShadow shadow;
    shadow.load(source, scene, rig, {.25f, .5f});

    const glm::vec3 eye{16, 3, 0};
    const auto paint = [&](float latest_x, float prior_x, glm::mat3 basis = glm::mat3(1)) {
        const glm::vec3 origin{latest_x, 3, 16};
        const LiveFrame frame{.position = origin, .rotation = basis, .display_y = origin.y};
        const BoardFrame deck{origin + glm::vec3(1, 0, 0), {1,0,0, 0,1,0, 0,0,1}};
        shadow.prepare_rival(scene, eye, rig, pose, frame, {prior_x, 3, 16}, deck);
        renderer.draws = renderer.submitted = 0;
        shadow.draw();
    };
    shadow.observe_rival_visibility(false, 0);
    paint(14, 14);
    check(renderer.uploads == 0 && renderer.draws == 0, "Hidden AI must not project its shadow");

    shadow.observe_rival_visibility(false, 1);
    const glm::mat3 turn{{0,0,1}, {0,1,0}, {-1,0,0}};
    paint(20, 18, turn);
    check(renderer.uploads == 1 && renderer.draws == 1 && renderer.submitted == 12,
          "Hidden AI warp did not submit projected sunlight with no model caster");
    const std::array point_ids{rig.info_point("point_lfoot"), rig.info_point("point_rfoot")};
    std::array<glm::vec3, 2> held;
    rig.info_points(point_ids, held, pose);
    const auto foot = turn * held[0];
    // The board query advances the caster from x=18 to x=20 for both
    // the rotated foot and the board, without moving the visible rider.
    position(renderer.vertices.at(0).position, {20 + foot.x, -.15f, 16 + foot.z});
    position(renderer.vertices.at(4).position, {20.75f, -.15f, 16.5f});

    shadow.observe_rival_visibility(false, 1);
    paint(21, 20);
    check(renderer.uploads == 1 && renderer.draws == 0, "The next hidden AI dispatch retained the warp shadow");

    shadow.observe_rival_visibility(false, 2);
    shadow.observe_rival_visibility(false, 2);
    paint(22, 21);
    check(renderer.uploads == 1 && renderer.draws == 0, "An earlier warp in the update batch reached Paint");

    scene.lighting.shadows = false;
    shadow.observe_rival_visibility(true, 2);
    paint(12, 12);
    check(renderer.draws == 1 && renderer.submitted == 12, "Coincident live origins must still cast a shadow");
    position(renderer.vertices.at(4).position, {12.75f, -.15f, 16.5f});

    // Only the latest position is within this lamp's sphere. Replacing
    // projected sun with a moving map must not delay the lamp caster.
    scene.lighting.shadows = true;
    scene.lamps.push_back({{{20, -1, 16}, {1, 1, 1}, 4}, 16});
    constexpr LampGrid::Lamp lamps[]{{20, 16, 4}};
    scene.lamp_grid = LampGrid(lamps);
    paint(20, 18, turn);
    check(renderer.submitted == 12, "Lamp selection used the previous painted position");
    position(renderer.vertices.at(0).position, {20 + foot.x, -.15f, 16 + foot.z});
    position(renderer.vertices.at(4).position, {20.75f, -.15f, 16.5f});
}

void strips() {
    const glm::vec3 origin(16, 1, 16);
    const ShadowLight sun{{16, -999, 16}, {0, -1, 0}, {.2f, .4f, .8f}, sunlight, 0};
    const glm::vec3 points[]{{0, 0, 0}, {0, 4, 0}, {2, 2, 0}, {3e-7f, 0, 0}};
    const ShadowLink links[]{{0, 1, 1, 1}, {0, 3, 1, 1}, {0, 2, 1, .5f}, {2, 2, 1, 1}};
    const Board board{{{-2, 0, 3}, {2, 0, 3}, {2, 0, -3}, {-2, 0, -3}}};
    ShadowCorner corners[8];
    check(project_shadow(flat, sun, {origin, glm::mat3(1)}, points, links, board, corners) == 8,
          "Parallel and collapsed links must leave no gaps");
    const glm::vec3 expected[]{{15, -.15f, 17}, {15, -.15f, 15}, {18.5f, -.15f, 15.5f}, {18.5f, -.15f, 16.5f},
                               {14, -.15f, 19}, {18, -.15f, 19}, {18, -.15f, 13}, {14, -.15f, 13}};
    for (unsigned i = 0; i < 8; ++i) {
        position(corners[i].position, expected[i]);
        check(corners[i].color == 0xffcc6633u, "Sunlight channel order or alpha");
    }
}

void secondary_strip_rounding() {
    const ShadowLight lamp{{0, -3, 0}, {0, -1, 0}, {1, 1, 1}, 1, 64};
    const glm::vec3 points[]{{0, 0, 0}, {1, 0, 1}};
    const ShadowLink links[]{{0, 1, .3f, .3f}};
    const Board board{};
    ShadowCorner corners[8];
    check(project_shadow(flat, lamp, {{0, 1, 0}, glm::mat3(1)}, points, links, board, corners) == 8,
          "Oblique lamp strip or board is missing");
    // The squared length is 2, so HTL stores 0x1.6a09e6p-1f for each
    // diagonal component. The longitudinal product is stored before the
    // transverse subtraction; rounding both products would give zero.
    check(corners[0].position.z == 0x1.5352ep-29f, "Lamp strip lost the residual at its first corner");
}

ShadowCorner corner(const HeightField& terrain, glm::vec3 origin, const ShadowLight& light) {
    ShadowCorner result[4];
    const Board board{{{0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}}};
    check(project_shadow(terrain, light, {origin, glm::mat3(1)}, {}, {}, board, result) == 4,
          "Missing board without links");
    return result[0];
}

void terrain() {
    // At spacing two the third trial (three world units) overshoots by
    // .025 world units, already within .02 cells. Do not halve it again.
    const glm::vec3 origin(16, -2.375f, 16);
    const glm::vec3 toward(.6f, -.8f, 0);
    const ShadowLight sun{origin + 1000.f * toward, toward, {1, 1, 1}, sunlight, 0};
    position(corner(flat, origin, sun).position, {14.2f, -.15f, 16});
    const ShadowLight horizontal{{1016, -1, 16}, {1, 0, 0}, {1, 1, 1}, sunlight, 0};
    position(corner(flat, {16, -1, 16}, horizontal).position, {-24, -.15f, 16});

    auto slope = flat;
    for (unsigned i = 0; i < slope.heights.size(); ++i)
        slope.heights[i] = (float(i % slope.columns) + 1) * slope.spacing - 16;
    // The spline evaluates to x - 16. A buried caster snaps vertically;
    // the unit normal is (1,-1,0)/sqrt(2), not straight up.
    const ShadowLight side{{-982, 4, 16}, {-1, 0, 0}, {1, 0, 0}, sunlight, 0};
    const auto hit = corner(slope, {18, 4, 16}, side);
    position(hit.position, {18, 1.85f, 16});
    check(hit.color == 0xff00004cu, "Signed sun cosine must wrap -180 to byte 76");

    // A vertical ray stays at X=6.36. Reconstructing world coordinates
    // mid-search moves it one cell-coordinate ULP up this steep slope.
    slope.spacing = 3;
    for (unsigned i = 0; i < slope.heights.size(); ++i)
        slope.heights[i] = (float(i % slope.columns) - 1) * 30;
    const ShadowLight vertical{{6.36f, -1000, 9}, {0, -1, 0}, {1, 1, 1}, sunlight, 0};
    const auto steep = corner(slope, {6.36f, 0, 9}, vertical).position;
    check(steep.x == 6.36f && steep.y == 3.4500036239624023f && steep.z == 9,
          "Shadow probe left grid space before reaching the receiver");
}

void stream_receivers() {
    // A horizontal ray never crosses flat ground. The last two budget
    // units still buy a full four-unit step, away from the light.
    position(stream_shadow_receiver(flat, {16, -1, 16}, {0, 0, -1}), {16, 0, 68});
    position(stream_shadow_receiver(flat, {16, 1, 16}, {1, 0, 0}), {16, 0, 16});

    auto slope = flat;
    for (unsigned i = 0; i < slope.heights.size(); ++i)
        slope.heights[i] = (float(i % slope.columns) + 1) * slope.spacing - 16;
    // On y = x - 16, the first trial at x=16 penetrates by .0075
    // or .0125 cells. Only the first is within the stream tolerance.
    position(stream_shadow_receiver(slope, {20, .015f, 16}, {1, 0, 0}), {16, 0, 16});
    // Trial 13 rolls back to the previous X but keeps the height at 16.
    position(stream_shadow_receiver(slope, {20, .025f, 16}, {1, 0, 0}), {16.0625f, 0, 16});
}

void lamps() {
    const glm::vec3 origin(16, 1, 16);
    ShadowLight lamp{{16, -2, 16}, {0, -1, 0}, {.8f, .4f, 3}, 2, 4};
    const auto color = [&] { return corner(flat, origin, lamp).color; };
    check(color() == 0xffff3366u, "Lamp attenuation, saturation or inclusive range before lift");
    lamp.position.z += 0x1p-12f;
    check(color() == 0, "Live lamp distance above range rounded onto the boundary");
    lamp.position.z = origin.z;
    lamp.range_squared = 3.99f;
    check(color() == 0, "Out-of-range lamp must be transparent");
    lamp.range_squared = 4;
    lamp.position.y = .5f;
    check(color() == 0, "Back-facing lamp must be transparent");
    lamp.position.y = 0;
    check(color() == 0, "Coincident lamp must be transparent");
    lamp.position.y = -.01f;
    lamp.intensity = .0005f;
    check(color() == 0xffff3366u, "Near lamp must floor squared distance only after normalization");

    lamp = {{16, -3, 16}, {0, -1, 0}, {.79411763f, 0, 0}, .2f, 9};
    check(color() == 0xff000004u, "Attenuation rounded before the final channel store");
}
} // namespace

int main() try {
    marker_links();
    distance_bands();
    board_offsets();
    recorded_placement();
    recorded_caster_cadence();
    remote_caster();
    rival_warp_caster();
    strips();
    secondary_strip_rounding();
    terrain();
    stream_receivers();
    lamps();
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
