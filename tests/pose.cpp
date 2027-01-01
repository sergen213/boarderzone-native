#include "pose.hpp"
#include "board_config.hpp"
#include "downhill.hpp"
#include "recorded_rig.hpp"
#include "replay_clock.hpp"
#include "ride_objects.hpp"
#include "rider_config.hpp"
 #include "model_axes.hpp"
 #include "ride_legs.hpp"
 #include "surrender/hx.hpp"
#include "trail_pose.hpp"
#include "trajectory.hpp"

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <limits>
#include <numbers>
#include <random>
#include <stdexcept>
#include <string>

namespace {
namespace fs = std::filesystem;
using nlohmann::json;
using namespace std::string_literals;

void check(bool condition, const char* reason) {
    if (!condition) throw std::runtime_error(reason);
}
void near(double actual, double expected) {
    if (!std::isfinite(actual) || std::abs(actual - expected) > 1e-6)
        throw std::runtime_error("Unexpected pose coordinate");
}
void point(const json& value, double x, double y, double z) {
    near(value.at(0).get<double>(), x);
    near(value.at(1).get<double>(), y);
    near(value.at(2).get<double>(), z);
}
void reject(auto operation, std::string_view reason) {
    try { operation(); }
    catch (const std::runtime_error& error) {
        if (std::string_view(error.what()).contains(reason)) return;
        throw;
    }
    throw std::runtime_error("Accepted invalid pose input");
}

struct Fixture {
    fs::path root = fs::temp_directory_path() / ("boarderzone-pose-" + std::to_string(std::random_device{}()));
    Fixture() {
        check(fs::create_directory(root), "Cannot create fixture");
        fs::create_directories(root / "Data/Characters");
    }
    ~Fixture() {
        std::error_code error;
        fs::remove_all(root, error);
    }
    void save(const char* relative, const std::string& bytes) const {
        std::ofstream file(root / relative, std::ios::binary);
        file.exceptions(std::ios::badbit | std::ios::failbit);
        file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
};

struct File {
    std::string bytes;
    void word(std::uint32_t n) {
        for (int i = 0; i < 4; ++i) bytes.push_back(static_cast<char>(n >> (i * 8)));
    }
    void number(float f) { word(std::bit_cast<std::uint32_t>(f)); }
    void name(const std::string& text) { bytes += text + '\0'; }
     void track(const char* bone, const char* parent, bool root, float x, float y, float tx, float ty = 0) {
        name("SIGN"); name(bone); name(parent); word(3); word(root);
        for (float t : {0.f, .5f, 2.f}) {
            number(t); number(x); number(y);
            number(root && t == 2 ? -1.5f * std::numbers::pi_v<float> : 0.f);
             number(root ? 4 * t : tx); number(ty); number(0);
        }
    }
    void part(const char* label, unsigned count) { name("SIGN"); name(label); word(count); }
    void influence(unsigned bone, float x, float y, float weight = 1, unsigned vertex = 0) {
        word(bone); number(x); number(y); number(0); number(weight); word(vertex);
    }
    std::string finish() { return bytes + "SIGN\0SIGN\0"s; }
};

std::string clip(bool hierarchy, float duration = 1.75f, const char* hand = "HAND") {
    File f;
    f.name("BONE"); f.word(4); f.number(duration);
    f.track(hierarchy ? "root" : "ROOT", hierarchy ? "scene" : "other", true, 0, 0, 0);
    constexpr float half_pi = std::numbers::pi_v<float> * 0.5f;
    // The animation uses different casing and sibling order; only the
    // hierarchy determines the hand's parent.
    if (hierarchy) f.track("hand", "rOoT", false, 0, 0, 0);
    f.track("other limb", "root", false, hierarchy ? half_pi : 0, hierarchy ? 0 : half_pi, hierarchy ? 4 : 8);
    if (!hierarchy) f.track(hand, "other limb", false, half_pi, half_pi, 2);
    f.track("probe", "root", false, 0, 0, hierarchy ? 0 : 6);
    return f.finish();
}

File skin(unsigned parts, const char* extra = "unused") {
    File f;
    f.name("SKIN"); f.word(parts); f.word(3);
    f.word(0); f.name("hAnD"); f.word(1); f.name(extra); f.word(2); f.name("rOoT");
    return f;
}

void check_board(boarder::PoseSampler& sampler) {
    const auto pose = sampler.sample(0);
    // A deliberately off-centre HX model. Convert Z-up, centre the box,
    // apply the configured translation and rotation, then the foot frame.
    surrender::Mesh mesh{};
    mesh.transform = {1,0,0,11, 0,1,0,9, 0,0,1,-7, 0,0,0,1};
    mesh.positions = {{1,2,3}, {5,2,3}, {3,3,4}, {3,1,2}, {999,999,999}};
    mesh.triangles = {{0,1,2}, {0,3,1}};
    const auto tri = boarder::parse_settings("tri.txt", "scale = {2,1,1};");
    const boarder::BoardPlacement board{{0, -1.57079633f, 0}, 2};
    const boarder::ModelAxes axes(boarder::Settings{});
    const auto deck = sampler.board_geometry(mesh, tri, board, axes);
    const auto world = [&](unsigned i) { return pose.board * glm::dvec4(deck.vertices.at(i), 1); };
    near(world(0).x, 1);
    near(world(1).x, 5);
    near(world(0).y, -1);
    near(world(0).z, -3);
    near(world(2).y, 0);
    near(world(2).z, -2.5);
    // An asymmetric deck makes max X different from half the range.
    const boarder::ModelAxes identity(boarder::parse_settings("axes", "object_default_x_angle = 0;"));
    mesh.positions = {{0,0,0}, {4,0,0}, {0,0,2}};
    mesh.triangles = {{0,1,2}};
    const boarder::BoardPlacement angled{{0, .785398163f, 0}};
    const auto unity = boarder::parse_settings("unit", "scale = {1,1,1};");
    auto slanted = sampler.board_geometry(mesh, unity, angled, identity);
    near(slanted.half_extent.x, std::sqrt(.5));
    near(slanted.half_extent.y, 1.5 * std::sqrt(.5));
    const auto measured = slanted.half_extent;
    const auto tip = slanted.vertices[1];
    slanted.turn_for_goofy();
    check(slanted.half_extent == measured, "Goofy moved the board probes");
    near(slanted.vertices[1].x, -tip.x);
    near(slanted.vertices[1].z, -tip.z);
    // The half-turn is a proper rotation in the already-scaled board frame.
    auto asymmetric = deck;
    asymmetric.turn_for_goofy();
    for (unsigned i = 0; i < 4; ++i) {
        near(asymmetric.vertices[i].x, -deck.vertices[i].x);
        near(asymmetric.vertices[i].y, deck.vertices[i].y);
        near(asymmetric.vertices[i].z, -deck.vertices[i].z);
    }
    const auto small = sampler.board_geometry(mesh, {}, {}, identity);
    near(small.half_extent.x, .02);
    near(small.half_extent.y, .005);
    mesh.positions.clear();
    reject([&] { sampler.board_geometry(mesh, tri, board, axes); }, "Empty board mesh");
    const auto sparse = boarder::first_board_mesh(boarder::parse_settings("tri.txt", R"(
        hx_mesh_name_lod0 = "not_defined"; hx_mesh_name_lod7 = "last"; hx_mesh_name_lod3 = "active";
    )"));
    check(sparse.index == 3 && sparse.name == "active", "Sparse board used the wrong mesh or lighting slot");
    const auto revised = boarder::first_board_mesh(boarder::parse_settings("tri.txt", R"(
        hx_mesh_name_lod0 = "old"; hx_mesh_name_lod2 = "preview"; hx_mesh_name_lod0 = "not_defined";
        hx_mesh_name_lod2 = "deck"; hx_mesh_name_lod01 = "other"; HX_MESH_NAME_LOD1 = "ignored";
    )"));
    check(revised.index == 2 && revised.name == "deck", "Board resolved a mesh before its last assignment");
    reject([] {
        boarder::first_board_mesh(boarder::parse_settings("tri.txt", R"(hx_mesh_name_space_model = "collision";)"));
    }, "Missing board mesh");
}

void trail_endpoints(const boarder::Installation& game, const boarder::ReplayAnimation& turned) {
    using namespace boarder;
    // None of the DAT records references canting_down0; reset must still
    // have access to that clip, not silently use the first DAT record.
    std::vector<ReplayAnimation> frames(12);
    frames[1] = frames[3] = turned;
    for (auto& frame : frames) frame.pose.first.first.index = 1;
    PoseSampler rig(game, "rider.txt", std::move(frames));

    Trajectory track;
    // A +90° yaw with off-unit rows; ghost geometry corrects even an
    // integral record's basis instead of passing the display node's basis.
    const glm::mat3 axes{{0, 0, -2}, {0, 1, 0}, {2, 0, 0}};
    for (int i = 0; i < 12; ++i) {
        track.points.push_back({2, 3, i * .25f});
        track.orientations.push_back(axes);
    }

    const std::array handles{rig.info_point("point_lhand"), rig.info_point("point_lelbow"),
                             rig.info_point("point_rhand"), rig.info_point("point_relbow")};
    using Points = std::array<glm::vec3, 4>;
    Points neutral, first, later;
    rig.info_points(handles, neutral, rig.helper_animation(std::nullopt));
    rig.info_points(handles, first, rig.recorded_animation(1));
    rig.info_points(handles, later, rig.recorded_animation(5));
    near(glm::distance(first[0], glm::vec3(.15625f, 0, -1.0625f)), 0);
    near(glm::distance(later[0], glm::vec3(1.0625f, 0, -.15625f)), 0);
    const auto placed = [&](const TrailPose& pose, std::size_t index, const Points& local) {
        const auto& p = track.points[index];
        const glm::vec3 expected_origin(p.x, p.y, p.z);
        check(pose.body == expected_origin, "Body mark used a socket instead of the rider origin");
        const Points world{pose.left_hand, pose.left_elbow, pose.right_hand, pose.right_elbow};
        for (std::size_t i = 0; i < world.size(); ++i)
            near(glm::distance(world[i], expected_origin + glm::vec3(local[i].z, local[i].y, -local[i].x)), 0);
    };

    const auto drawn = rig.sample(.03);
    const auto drawn_vertex = drawn.positions.front();
    TrailPoseSampler trails(rig);
    placed(trails.recorded(track, 5), 5, later); // Direct seek after the new cache takes effect.
    placed(trails.recorded(track, 0), 0, neutral);
    placed(trails.recorded(track, 1), 1, first);
    placed(trails.recorded(track, 4), 4, first); // Emit before refreshing this tick.
    placed(trails.recorded(track, 5), 5, later);

    constexpr RideBasis identity{1,0,0, 0,1,0, 0,0,1};
    const auto count = track.points.size();
    const auto cold = rig.published_board(track, RecordedRig::before(count, 0));
    check(cold.rotation == identity && cold.position == glm::vec3(0), "First effect invented a board pose");

    track.orientations[0] = glm::mat3(1);
    track.orientations[1] = {{0, 0, -1}, {0, 1, 0}, {1, 0, 0}};
    track.points[0] = {1, 2, 3};
    track.points[1] = {2, 3, 4};
    const auto board = [&](RecordedRig state, glm::vec3 origin, glm::vec3 along) {
        const auto frame = rig.published_board(track, state);
        near(glm::distance(frame.position, origin), 0);
        near(glm::distance(glm::vec3(frame.rotation[2], frame.rotation[5], frame.rotation[8]), along), 0);
    };

    // The regular feet held from record 0 are placed by record 1's
    // rotation, origin, and reversed span, not by record 0's stance.
    // Both helper midpoints and the authored offset lie in XZ. The
    // .09375 mean leg adjustment belongs only to the display skeleton.
    board({0, 1}, {1.9375f, 3, 2.90625f}, {-1, 0, 0});
    // Conversely, hold reflected feet but use the unflipped record 0
    // span. The signed DAT leg corrections must not move these points.
    board({1, 0}, {.9375f, 2, 1.90625f}, {-1, 0, 0});
    // Reset skin is not an alias for record zero, and the rig can sample
    // it despite the DAT never referencing clip zero.
    const auto neutral_board = rig.published_board(track, {std::nullopt, 1});
    check(glm::distance(neutral_board.position, glm::vec3(1.9375f, 3, 2.90625f)) > .01f,
          "Neutral helper frame ignored its clip phase");

    near(glm::distance(drawn.positions.front(), drawn_vertex), 0);
    const auto held = rig.published_board(track, RecordedRig::before(count, 1));
    const auto repainted = rig.sample_replay({0, 1, .5f});
    const auto repainted_vertex = repainted.positions.front();
    board({0, 1}, {1.9375f, 3, 2.90625f}, {-1, 0, 0});
    const auto again = rig.published_board(track, RecordedRig::before(count, 1));
    check(again.rotation == held.rotation && again.position == held.position,
          "Display sampling replaced the preceding board publication");
    near(glm::distance(rig.sample_replay({0, 1, .5f}).positions.front(), repainted_vertex), 0);
}

 void stance_switch(const Fixture& fixture) {
     fixture.save("Data/Characters/player_types.txt", R"(
         player { player_config_file = "rider.txt"; bone_config_file = "bones.txt"; mesh_config_file = "mesh.txt"; };
     )");
     fixture.save("rider.txt", R"(
         uniform_scale = 0.015625; board_offset = {0.03125,0,0.0625}; board_scale = {0.875,1,0.9};
     )");
     fixture.save("bones.txt", R"(
         bone_config { def_skl = "legs.skl"; info_skin = "boots.skn"; };
         sequence_data {
             seq { handle = "canting_down0"; filename = "legs.skl"; };
             seq { handle = "canting_down0_tilt"; filename = "legs.skl"; };
         };
         info_skin {
             skin_point { handle = "point_hips"; };
             skin_point { handle = "point_lfoot"; };
             skin_point { handle = "point_rfoot"; };
             skin_point { handle = "point_board_triangle"; };
             skin_point { handle = "point_relbow"; };
             skin_point { handle = "point_lhand"; };
             skin_point { handle = "point_rhand"; };
             skin_point { handle = "point_lelbow"; };
         };
     )");
     fixture.save("mesh.txt", R"(skin { skin_file = "boots.skn"; skin_name = "boots"; };)");
     File legs;
     legs.name("BONE"); legs.word(7); legs.number(2);
     legs.track("root", "scene", true, 0, 0, 0);
     legs.track("Bip01 L Thigh", "root", false, 0, 0, 20);
     legs.track("Bip01 L Calf", "Bip01 L Thigh", false, 0, 0, 24, -32);
     legs.track("Bip01 L Foot", "Bip01 L Calf", false, 0, 0, -24, -32);
     legs.track("Bip01 R Thigh", "root", false, 0, 0, -20);
     legs.track("Bip01 R Calf", "Bip01 R Thigh", false, 0, 0, 24, -32);
     legs.track("Bip01 R Foot", "Bip01 R Calf", false, 0, 0, -24, -32);
     fixture.save("legs.skl", legs.finish());
     File boots;
     boots.name("SKIN"); boots.word(9); boots.word(2);
     boots.word(0); boots.name("Bip01 L Foot"); boots.word(1); boots.name("Bip01 R Foot");
     boots.part("boots", 4);
     boots.influence(0, 0, 0); boots.influence(1, 0, 0, 1, 1);
     boots.influence(0, 0, -8, 1, 2); boots.influence(1, 0, -8, 1, 3);
     boots.part("point_lfoot", 1); boots.influence(0, 0, -8);
     boots.part("point_rfoot", 1); boots.influence(1, 0, -8);
     boots.part("point_board_triangle", 1); boots.influence(0, 0, 0);
     boots.part("point_hips", 2);
     boots.influence(0, 0, -4, .25f); boots.influence(1, 0, -4, .75f);
     boots.part("point_lelbow", 1); boots.influence(0, 0, -8);
     boots.part("point_lhand", 2);
     boots.influence(0, 0, -4, .25f); boots.influence(1, 0, -4, .75f);
     boots.part("point_relbow", 1); boots.influence(0, 0, 0);
     boots.part("point_rhand", 1); boots.influence(1, 0, -8);
     fixture.save("boots.skn", boots.finish());
 
     File replay;
     for (auto word : {5, 3, 2, 1, 0, 4}) replay.word(word);
     replay.name("x");
     replay.bytes.append(109, '\0');
     replay.word(0); replay.word(0); replay.number(1); // final key turns the root 90 degrees
     replay.bytes.append(80, '\0');
     replay.number(.25f); replay.number(-.0625f); replay.bytes.push_back(1);
     replay.bytes.append(8 + 2 * 109, '\0'); // padding, regular again, surplus slot
     fixture.save("switch.dat", replay.bytes);
 
     const boarder::Installation game(fixture.root);
     boarder::PoseSampler recorded(game, "rider.txt", "switch.dat");
     const auto attachment = [&](const boarder::RiderPose& pose, bool flipped, double amount) {
         check(pose.flip_z == flipped, "Wrong stance for corrected boots");
         // Two 40-unit links, neutral reach 64, scale 1/64. The clip
         // switches instantly; the signed changes in reach do not.
         const auto orient = [&](double x, double y) {
             return flipped ? glm::dvec3(-y, x, 0) : glm::dvec3(x, y, 0);
         };
         const auto left = orient(.3125, -1 + .25 * amount);
         const auto right = orient(-.3125, -1 - .0625 * amount);
         const auto along = glm::normalize(left - right);
         const glm::dvec3 across(-along.y, along.x, 0);
         const auto midpoint = .5 * (left + right);
         near(glm::distance(pose.positions[0], left), 0);
         near(glm::distance(pose.positions[1], right), 0);
         near(glm::distance(pose.positions[2], left - .125 * across), 0);
         near(glm::distance(pose.positions[3], right - .125 * across), 0);
         near(glm::distance(glm::dvec3(pose.board[2]), along), 0);
         near(glm::distance(glm::dvec3(pose.board[3]), midpoint - .09375 * across + .0625 * along), 0);
     };
     attachment(recorded.sample(.0025), true, .25);
     attachment(recorded.sample(.0075), true, .75);
     attachment(recorded.sample(.01), true, 1);
     attachment(recorded.sample(.0125), false, .75);
     attachment(recorded.sample(.02), false, 0);
     attachment(recorded.sample(.0025), true, .25);

     // The destination tree and flip can take effect before either leg
     // receives the destination's signed adjustment.
     attachment(recorded.sample(0), false, 0);
     attachment(recorded.sample_replay({0, 1, 0}), true, 0);
     attachment(recorded.sample_replay({0, 1, 1}), true, 1);
     attachment(recorded.sample(0), false, 0);
 
     const auto report = boarder::inspect_pose(game, "rider.txt", "switch.dat", .01);
     check(report.at("corrections_applied") == true, "Corrected boots reported as uncorrected");
     point(report.at("lods")[0].at("positions")[0], .75, .3125, 0);
 
     // Display corrections must not feed back into the next terrain probe.
     boarder::ReplayAnimation turn{};
     turn.pose.first.first.phase = 1;
     turn.flip_output_z = true;
     turn.left_leg_adjustment = .25f;
     turn.right_leg_adjustment = -.0625f;
     boarder::PoseSampler live(game, "rider.txt", turn);
     const auto raw = live.sample_feet(turn);
     near(raw.left_foot.z, -1);
     near(raw.right_foot.z, -1);
     near(raw.left_helper.z, -1.125);

     // The weighted helper is first in the rig but last in the SKN. Its
     // uncorrected authored position is (-10,-68,0) before the root turn.
     const std::array handles{live.info_point("point_lfoot"), live.info_point("point_hips")};
     check(handles[1] == 0 && handles[0] == 1, "Wrong info skin point order");
     std::array<glm::vec3, 2> points;
     live.info_points(handles, points, turn);
     near(glm::distance(points[0], raw.left_helper), 0);
     near(glm::distance(points[1], glm::vec3(.15625f, 0, -1.0625f)), 0);
     recorded.info_points(handles, points, recorded.recorded_animation(0));
     near(glm::distance(points[1], glm::vec3(1.0625f, 0, -.15625f)), 0);
     recorded.info_points(handles, points, recorded.recorded_animation(1));
     near(glm::distance(points[1], glm::vec3(.15625f, 0, -1.0625f)), 0);
     reject([&] { live.info_point("boots"); }, "Missing info skin point");
     reject([&] { live.head_markers(turn); }, "Missing info skin point");
     near(live.live_pose().positions[0].x, .75);
     const auto board = live.composed_deck();
     const double span = std::sqrt(5.);
     near(board[2].x, 2 / span);
     near(board[2].z, -1 / span);
     near(board[3].x, (.125 - .09375) / span);
     near(board[3].z, -.90625 - (.1875 + .0625) / span);

     // A translated quarter turn about X maps game-local (x,y,z) to
     // (x,-z,y). The binding includes off-ankle foot markers and X/Z
     // attachment offsets, so using raw helpers or rotating twice fails.
     boarder::RideBody body{};
     body.position = {3, 2, 5};
     body.rotation = {1,0,0, 0,0,-1, 0,1,0};
     const auto check_deck = [&](glm::dvec3 center, glm::dvec3 width, glm::dvec3 length) {
         const auto drawn = live.display_board(body);
         const auto axis = [&](int i) {
             return glm::dvec3(drawn.rotation[i], drawn.rotation[i + 3], drawn.rotation[i + 6]);
         };
         near(glm::distance(glm::dvec3(drawn.position), center), 0);
         near(glm::distance(axis(0), width), 0);
         near(glm::distance(axis(1), glm::dvec3(0, 0, -1)), 0);
         near(glm::distance(axis(2), length), 0);
     };
     check_deck({3 + .03125 / span, 2 + .90625 + .25 / span, 5},
                {1 / span, -2 / span, 0}, {2 / span, 1 / span, 0});
     auto forward = turn;
     forward.flip_output_z = false;
     live.set_live_pose(forward);
     // Sampling the flipped raw pose must not replace the corrected display.
     live.sample_feet(turn);
     check_deck({3 - .21875 / span, 2 - .90625 - .125 / span, 5},
                {1 / span, 2 / span, 0}, {-2 / span, 1 / span, 0});
     trail_endpoints(game, turn);
 }
 
void sparse_rig(const Fixture& fixture) {
    using namespace boarder;
    fixture.save("Data/Characters/player_types.txt", R"(
        player { player_config_file = "rider.txt"; bone_config_file = "bones.txt"; };
    )");
    fixture.save("Data/Characters/plrgencnf.txt", "player_init_speed=4;");
    fixture.save("Data/Characters/morph_cnf.txt", "default_trans_speed=0.5;");
    fixture.save("rider.txt", "uniform_scale=0.01;");
    fixture.save("bones.txt", R"(
        sequence_data {
            seq { handle="trick0"; filename="first.skl"; };
            seq { handle="landing"; filename="second.skl"; break_point=0.4; break_point=0.075; };
            seq { handle="trick1"; };
        };
    )");
    const Installation game(fixture.root);
    const RiderConfig config(game, "rider.txt");
    DownhillState body{};
    body.motion.no_contact = true;
    const auto grab = [&](int request) {
        RideAnimator animator(config);
        RidePoseInput input{};
        input.state = 6;
        input.trick = request;
        // The configured riding transition is not the grab transition.
        for (int i = 0; i < 17; ++i) animator.step(input, body, {});
        check(animator.state() == 1, "Grab handoff completed early on a partial morph file");
        animator.step(input, body, {});
        check(animator.state() == 6, "Grab handoff did not complete after passing weight one");
        for (int i = 0; i < 3; ++i) animator.step(input, body, {});
        return animator.current().pose.first.first.phase;
    };
    check(grab(1) == 0 && grab(2) == .075f, "Sequence break points did not follow assignment order");
    reject([&] { grab(3); }, "Missing animation handle: trick2");
    fixture.save("bones.txt", R"(sequence_data {
        seq { handle="trick0"; filename="first.skl"; };
        seq { filename="other.skl"; };
    };)");
    reject([&] { grab(1); }, "Duplicate animation handle: trick0");
    fixture.save("bones.txt", R"(sequence_data {
        seq { handle="trick0"; filename="first.skl"; break_point=broken; };
    };)");
    reject([&] { grab(1); }, "Invalid numeric value for break_point");
    fixture.save("Data/Characters/morph_cnf.txt", "trick_morphing_speed=bad;");
    reject([&] { grab(1); }, "Invalid numeric value for trick_morphing_speed");
}

void exercise(const Fixture& fixture) {
    fixture.save("Data/Characters/player_types.txt", R"(
        player { player_config_file = "rider.txt"; bone_config_file = "bones.txt"; mesh_config_file = "mesh.txt"; };
    )");
    fixture.save("rider.txt", "uniform_scale=1; board_offset={0,0,0}; board_scale={1,1,1};"
                              "uniform_scale=0.5; board_offset={1,2,3}; board_scale={2,1,1};");
    fixture.save("bones.txt", R"(
        bone_config { def_skl = "bind.skl"; info_skin = "helpers.skn"; };
        sequence_data {
            seq { handle = "canting_down0"; filename = "move.skl"; };
            seq { handle = "canting_down0_tilt"; filename = "bind.skl"; };
            seq { handle = "turn_source"; filename = "turn.skl"; };
            seq { handle = "canting_down1"; };
        };
        info_skin {
            skin_point { handle = "point_rfoot"; };
            skin_point { handle = "point_lfoot"; };
            skin_point { handle = "point_board_triangle"; };
            skin_point { handle = "point_probe"; };
        };
    )");
    const std::string diagnostic_mesh = R"(
        skin { skin_file = "body.skn"; skin_name_lod0 = "body"; skin_name_lod1 = "arm";
               skin_file_lod2 = "coarse.skn"; skin_name_lod2 = "coarse"; skin_name_lod3 = "far"; };
    )";
    fixture.save("mesh.txt", diagnostic_mesh);
    fixture.save("bind.skl", clip(true));
    fixture.save("move.skl", clip(false));
    fixture.save("turn.skl", clip(false, 2.f));
    fixture.save("missing.skl", clip(false, 1.75f, "hand_"));
    fixture.save("aliased.skl", clip(false, 1.75f, "OTHER LIMB"));
    auto body = skin(3);
    body.part("arm", 1); body.influence(0, 0, 0);
    body.part("body", 3);
    body.influence(0, 0, 1, .75f); body.influence(2, 1, 0, .25f); body.influence(2, 0, 2, 1, 1);
    body.part("far", 1); body.influence(2, 0, 0);
    fixture.save("body.skn", body.finish());
    auto coarse = skin(1);
    coarse.part("coarse", 1); coarse.influence(2, -4, 0);
    fixture.save("coarse.skn", coarse.finish());
    auto helpers = skin(4, "probe");
    helpers.part("point_lfoot", 1); helpers.influence(2, 1, 0);
    helpers.part("point_board_triangle", 1); helpers.influence(2, 1, -1);
    helpers.part("point_rfoot", 1); helpers.influence(2, -1, 0);
    // The extra vertex is not an information point and must not contribute.
    helpers.part("point_probe", 2); helpers.influence(1, 0, 0); helpers.influence(0, 100, 100, 1, 1);
    fixture.save("helpers.skn", helpers.finish());

    File replay;
    for (auto word : {5, 7, 2, 1, 0, 4}) replay.word(word);
    replay.name("x");
    // First pair reuses the same clip at different phases. Second references
    // the bind pose. All translations are sampled before parent composition.
    for (float weight : {.25f, 1.f}) {
        replay.word(0); replay.word(0); replay.number(0); replay.number(.5f); replay.number(.5f);
        replay.word(1); replay.word(1); replay.number(0); replay.number(0); replay.number(0);
        replay.number(weight);
        replay.bytes.append(65, '\0');
    }
    const auto record = [&](unsigned id, float phase, bool flip) {
        replay.word(id); replay.word(0); replay.number(phase);
        replay.bytes.append(88, '\0');
        replay.bytes.push_back(flip);
        replay.bytes.append(8, '\0');
    };
    record(2, 1, false);
    record(2, 0, true);
    record(2, 1, true);
    record(1, 0, false);
    record(2, 1, true);
    replay.bytes.append(109, '\0');
    fixture.save("blend.dat", replay.bytes);
    const boarder::Installation game(fixture.root);
    const auto pose = [&](double seconds) { return boarder::inspect_pose(game, "Rider.txt", "Move.skl", seconds); };
    const auto start = pose(-4);
    const auto& lod = start.at("lods").at(0);
    point(lod.at("positions").at(0), 1.25, 0, 0);
    point(lod.at("positions").at(1), 0, 1, 0);
    point(lod.at("bounds").at("min"), 0, 0, 0);
    point(lod.at("bounds").at("max"), 1.25, 1, 0);
    point(start.at("lods").at(2).at("positions").at(0), -2, 0, 0);
    point(start.at("board").at("origin"), 3, -1, -2);
    point(start.at("board").at("basis_columns").at(1), 0, 0, -1);

    // A quarter of the second key interval: shortest-arc nlerp from 0 to
    // -270 degrees differs both from Euler interpolation and from slerp.
    const auto sample = pose(.875);
    const double angle = 2 * std::atan(1 / (3 * std::sqrt(2.) + 1));
    const double c = std::cos(angle), s = std::sin(angle);
    const auto& hand = sample.at("bones").at(1);
    check(hand.at("name") == "hand", "Raw keys changed the hierarchy's bone spelling");
    point(hand.at("local").at("position"), 1, 0, 0);
    point(hand.at("global").at("position"), 1.75 + c, s, 0);
    point(sample.at("lods").at(0).at("positions").at(0), 1.75 + 1.25*c, 1.25*s, 0);
    point(sample.at("board").at("origin"), 1.75 + 3*c + s, 3*s - c, -2);
    const auto end = pose(100);
    point(end.at("bones").at(0).at("global").at("position"), 3.5, 0, 0);
    reject([&] { pose(std::numeric_limits<double>::infinity()); }, "finite");
    reject([&] { boarder::inspect_pose(game, "rider.txt", "missing.skl", 0); }, "Missing hierarchy bone: hand_");
    reject([&] { boarder::inspect_pose(game, "rider.txt", "aliased.skl", 0); }, "Missing animation track: hand");

    const auto blended = boarder::inspect_pose(game, "rider.txt", "blend.dat", .009);
    check(blended.at("sample") == 0 && blended.at("seconds") == 0, "Diagnostic interpolated between ticks");
    point(blended.at("bones").at(0).at("local").at("position"), .65625, 0, 0);
    point(blended.at("bones").at(1).at("local").at("position"), .75, 0, 0);
    const auto last = boarder::inspect_pose(game, "rider.txt", "blend.dat", .07);
    point(last.at("bones").at(1).at("local").at("position"), 1, 0, 0);
    // The unreferenced leaf belongs to root even though the clip calls it
    // the hand's parent. Nested in-place blends and endpoint selection
    // preserve its seeded key while the neighboring visible hand animates.
    for (const auto* report : {&blended, &last}) {
        const auto& local = report->at("bones").at(2).at("local");
        point(local.at("position"), 2, 0, 0);
        const auto& q = local.at("rotation_wxyz");
        near(q.at(0).get<double>(), std::sqrt(.5));
        near(q.at(1).get<double>(), std::sqrt(.5));
        near(q.at(2).get<double>(), 0);
        near(q.at(3).get<double>(), 0);
    }
    point(last.at("bones").at(2).at("global").at("position"), 0, 2, 0);
    point(start.at("bones").at(2).at("local").at("position"), 4, 0, 0);
    check(last.at("sample") == 6, "Terminal replay sample read sentinel pose");
    boarder::PoseSampler recorded(game, "rider.txt", "blend.dat");
    near(recorded.duration(), .07);
    const auto first_pose = recorded.sample(-1).positions.front();
    point(blended.at("lods").at(0).at("positions").at(0), first_pose.x, first_pose.y, first_pose.z);
    const auto nested = recorded.sample(.005);
    // The rider uses the authored root rotation but ignores its translation.
    near(nested.positions[1].x + nested.board[2].y, 0);

    // Halfway from the bind pose to turn's final key the root faces +45°,
    // and the hand's local +Y points along (2,2,1)/3. Compose *after* blending.
    const auto middle = recorded.sample(.015);
    const double diagonal = std::sqrt(.5);
    near(middle.positions[0].x, .5 * diagonal);
    near(middle.positions[0].y, diagonal);
    near(middle.positions[0].z, .125);
    near(middle.board[3].x, 4 * diagonal);
    near(middle.board[3].y, 2 * diagonal);
    check(!middle.flip_z, "Unexpected stance in unflipped interval");

    // Same clip, opposite quaternion hemispheres: sample each phase first.
    // The flag is metadata, not a reflection of the skeleton or the board.
    const auto quarter = recorded.sample(.0325);
    check(quarter.flip_z, "Lost stance inside flipped interval");
    near(quarter.positions[0].x, 1.25*c);
    near(quarter.positions[0].y, 1.25*s);
    near(quarter.board[3].x, 3*c + s);
    near(quarter.board[3].z, -2);

    // A fractional sample across a flip selects the next whole tree. Check
    // both directions and revisit evicted records, including noisy timestamps.
    const auto boundary = [&](double time, bool flip, double body_x, double board_x) {
        const auto frame = recorded.sample(time);
        check(frame.flip_z == flip, "Wrong stance at replay boundary");
        near(frame.positions[0].x, body_x);
        near(frame.board[3].x, board_x);
    };
    boundary(.021, true, 1.25, 3);
    boundary(.03, true, 1.25, 3);
    for (double time : {.045, .05, double(.05f), .05 + 1e-13}) boundary(time, false, .125, 3);
    boundary(.02, false, 0, 1);
    for (double time : {.051, .07, 9.}) boundary(time, true, 0, 1);

    // With matching stances, zero still selects the next complete tree.
    const auto first_record_position = recorded.sample(0).positions.front();
    const auto next_record_position = recorded.sample(.01).positions.front();
    check(glm::distance(first_record_position, next_record_position) > .01, "Expected distinct replay trees");
    near(glm::distance(recorded.sample_replay({0, 1, 0}).positions.front(), next_record_position), 0);
    near(glm::distance(recorded.sample(0).positions.front(), first_record_position), 0);

    const auto full_blend = recorded.sample_replay({1, 2, 1});
    check(!full_blend.flip_z, "Unexpected stance at the end of a matching-stance blend");
    near(full_blend.positions[0].x, 0);
    near(full_blend.board[3].x, 1);
    const auto again = recorded.sample(.015);
    near(again.positions[0].z, .125);
    reject([&] { recorded.sample(std::numeric_limits<double>::infinity()); }, "finite");

    // A course may supply a single decoded record, without a DAT filename
    // or a trailing slot. Every time must select that record.
    boarder::ReplayAnimation only{};
    only.pose.first.first = {2, 1};
    only.flip_output_z = true;
    boarder::PoseSampler single(game, "rider.txt", std::vector{only});
    const auto only_pose = [](const boarder::RiderPose& frame) {
        check(frame.flip_z, "Lost stance of single decoded record");
        near(frame.positions[0].x, 0);
        near(frame.board[3].x, 1);
    };
    for (double time : {0., .005, 1.}) only_pose(single.sample(time));
    only_pose(single.sample_replay({0, 0, 0}));
    boarder::Trajectory singleton;
    singleton.points.push_back({2, 3, 4});
    singleton.orientations.emplace_back(1);
    const auto lone_board = single.published_board(singleton, boarder::RecordedRig::after(1, 0));
    const auto terminal_board = single.published_board(singleton, boarder::RecordedRig::before(1, 100));
    check(lone_board.position == terminal_board.position && lone_board.rotation == terminal_board.rotation,
          "Singleton replay lost its board at the playback bound");
    reject([&] { boarder::PoseSampler empty(game, "rider.txt", std::vector<boarder::ReplayAnimation>{}); },
           "Empty replay");

    // Live input changes without a timeline. The board uses unit axes, not
    // the mesh scales, and applies the reflected longitudinal offset once.
    boarder::ReplayAnimation live_frame{};
    live_frame.pose.first.first = {0, 0};
    live_frame.pose.second.first = {43, 0}; // absent, but inactive
    boarder::PoseSampler live(game, "rider.txt", live_frame);
    // A terminal bone used only by a deferred info-skin helper is active,
    // too. Its authored +X position maps to +Z in uncorrected rider axes.
    const std::array probe{live.info_point("point_probe")};
    std::array<glm::vec3, 1> probe_position;
    live.info_points(probe, probe_position, live_frame);
    near(glm::distance(probe_position[0], glm::vec3(0, 0, 3)), 0);
    const auto board_start = live.composed_deck();
    near(board_start[0].x, 1);
    near(board_start[1].y, 1);
    near(board_start[2].z, 1);
    near(board_start[3].x, 1);
    near(board_start[3].y, 2);
    near(board_start[3].z, 3);
    // The clip lasts 1.75s, but its final authored key is at 2s.
    auto outside = live_frame;
    outside.pose.first.first.phase = 1;
    live.set_live_pose(outside);
    const auto at_duration = live.composed_deck();
    outside.pose.first.first.phase = 2;
    live.set_live_pose(outside);
    check(live.composed_deck() == at_duration, "Sample exceeded the clip header duration");
    outside.pose.first.first.phase = -.25f;
    live.set_live_pose(outside);
    check(live.composed_deck() == board_start, "Negative clip phase extrapolated before the first key");
    const auto resting = live.live_pose();
    near(resting.positions.front().x, 1.25);
    live.set_live_pose(only);
    const auto turned = live.composed_deck();
    near(turned[2].x, 1);
    near(turned[3].x, 3);
    near(turned[3].z, -1);
    // No render between these physics steps: querying the attachment must
    // not deform the borrowed vertices. Rendering uses the latest input.
    near(resting.positions.front().x, 1.25);
    only.pose.first.first.phase = 0;
    live.set_live_pose(only);
    near(live.composed_deck()[3].z, 3);
    const auto flipped = live.live_pose();
    check(flipped.flip_z, "Lost live stance");
    near(flipped.positions.front().x, 1.25);
    near(flipped.board[3].x, 3);
    live_frame.pose.first = {{0, 0}, {0, .5f}, .5f};
    live_frame.pose.second.first = {1, 0};
    live_frame.pose.second_weight = .25f;
    live.set_live_pose(live_frame);
    const auto blended_live = live.live_pose();
    check(!blended_live.flip_z, "Stale live stance");
    near(blended_live.positions.front().x, first_pose.x);
    near(blended_live.positions.front().y, first_pose.y);
    near(blended_live.positions.front().z, first_pose.z);
    near(live.live_pose().positions.front().x, first_pose.x);

    // Two reviews can address the same pair and held board key on the
    // same equipped rig. The second must not inherit the first skin or feet.
    const std::array first_review{live_frame, only};
    const std::array next_review{live_frame, live_frame};
    live.begin_review(first_review);
    const auto reviewed = live.sample_replay({0, 1, 0});
    const auto old_board = live.published_board(singleton, {1, 0});
    check(reviewed.flip_z, "An exact replay tick must use the destination stance");
    near(reviewed.positions.front().x, 1.25);
    live.end_review();
    live.set_live_pose(live_frame);
    check(!live.live_pose().flip_z, "Returning to live retained the borrowed stance");
    near(live.live_pose().positions.front().z, first_pose.z);
    live.begin_review(next_review);
    const auto replaced = live.sample_replay({0, 1, 0});
    check(!replaced.flip_z, "A new review reused the prior pair's stance");
    near(replaced.positions.front().x, first_pose.x);
    check(live.published_board(singleton, {1, 0}).position != old_board.position,
          "A new review reused the previous recording's held feet");
    live.end_review();

    boarder::PoseSampler sampler(game, "rider.txt", "move.skl");
    near(sampler.duration(), 1.75);
    check_board(sampler);
    // Cross the non-uniform key boundary in both directions, repeat the
    // terminal sample, then seek back after a rejected timestamp.
    for (double time : {-1., .1, .5, .875, 1.75, 5., 1.3, .875, .25, 0.}) {
        const auto frame = sampler.sample(time);
        check(!frame.flip_z, "Raw clip acquired replay stance");
        const auto diagnostic = pose(time);
        const auto& expected = diagnostic.at("lods").at(0).at("positions");
        check(frame.positions.size() == expected.size(), "Wrong number of skinned vertices");
        for (unsigned i = 0; i < frame.positions.size(); ++i) {
            const auto& p = frame.positions[i];
            point(expected.at(i), p.x, p.y, p.z);
        }
        const auto& board = diagnostic.at("board");
        const auto origin = frame.board[3];
        point(board.at("origin"), origin.x, origin.y, origin.z);
        for (unsigned axis = 0; axis < 3; ++axis) {
            const auto basis = frame.board[axis];
            point(board.at("basis_columns").at(axis), basis.x, basis.y, basis.z);
        }
    }
    reject([&] { sampler.sample(std::numeric_limits<double>::quiet_NaN()); }, "finite");
    reject([&] { sampler.sample(-std::numeric_limits<double>::infinity()); }, "finite");

    // A renderable rig needs both names. A partial file override must use
    // both defaults; a complete override may select unrelated HX/SKN names.
    fixture.save("mesh.txt", R"(
        skin {
            mesh_file = "base.hx"; skin_file = "body.skn";
            skin_name_lod0 = "missing_mesh";
            skin_mesh_name_lod1 = "near_mesh"; skin_name_lod1 = "not_defined"; skin_name_lod1 = "body";
            skin_file_lod1 = "absent.skn"; visible_pixel_radius_lod1 = 10; visible_pixel_radius_lod1 = 90;
            skin_mesh_name_lod2 = "missing_skin"; skin_name_lod2 = "not_defined";
            skin_mesh_name_lod3 = "mid_mesh"; skin_name_lod3 = "arm";
            mesh_file_lod3 = "ignored.hx"; skin_file_lod3 = "not_defined";
            skin_mesh_name_lod4 = "far_mesh"; skin_name_lod4 = "coarse";
            mesh_file_lod4 = "other.hx"; skin_file_lod4 = "absent.skn"; skin_file_lod4 = "coarse.skn";
            visible_pixel_radius_lod4 = 2;
        };
    )");
    boarder::PoseSampler sparse(game, "rider.txt", std::vector{only});
    const auto skins = sparse.skins();
    near(sparse.uniform_scale(), .5);
    check(skins.size() == 3 && skins[0].slot == 1 && skins[1].slot == 3 && skins[2].slot == 4,
          "Missing skin pairs did not compact in slot order");
    check(skins[0].mesh_file == "base.hx" && skins[0].vertices == 2 && skins[0].pixels == 90 &&
          skins[1].mesh_file == "base.hx" && skins[1].pixels == .5f, "Partial skin file override used");
    check(skins[2].mesh_file == "other.hx" && skins[2].mesh_name == "far_mesh" &&
          skins[2].pixels == 2 && skins[2].vertices == 1, "Lost final skin override");
    near(sparse.sample(0).positions.front().x, 1.25);
    near(sparse.sample(0, 2).positions.front().x, -2);
    const auto board_only = sparse.sample(0, std::nullopt);
    check(board_only.positions.empty(), "Distant rider still skinned");
    check(board_only.board == sparse.sample(0, 2).board, "Board moved at body cutoff");
    near(sparse.sample(0, 1).positions.front().x, 1);
    near(sparse.sample(0).positions.front().x, 1.25);
    const auto sparse_report = pose(0);
    check(sparse_report.at("lods").size() == 3 && sparse_report.at("lods")[2].at("level") == 4,
          "Inspection lost authored slots");
    point(sparse_report.at("lods")[2].at("positions")[0], -2, 0, 0);
    boarder::PoseSampler preview(game, "rider.txt", "move.skl");
    check(preview.skins().size() == 1 && preview.skins()[0].slot == 1, "Preview bound more than first valid level");
    boarder::PoseSampler sparse_live(game, "rider.txt", only);
    near(sparse_live.live_pose(2).positions.front().x, -2);
    near(sparse_live.live_pose().positions.front().x, 1.25);
    only.pose.first.first.phase = 1;
    sparse_live.set_live_pose(only);
    near(sparse_live.live_pose().positions.front().y, 1.25);
    near(sparse_live.live_pose(2).positions.front().y, -2);

    fixture.save("mesh.txt", R"(skin { mesh_file = "base.hx"; skin_file = "body.skn"; skin_name_lod0 = "body"; };)");
    reject([&] { pose(0); }, "No rider skin levels");
    fixture.save("mesh.txt", diagnostic_mesh);

    // The SKN spells the later bone exactly, but BNI binds to the first match.
    File duplicate;
    duplicate.name("BONE"); duplicate.word(4); duplicate.number(2);
    duplicate.track("root", "scene", true, 0, 0, 0);
    duplicate.track("HAND", "root", false, 0, 0, 2);
    duplicate.track("hAnD", "root", false, 0, 0, 100);
    duplicate.track("probe", "root", false, 0, 0, 0);
    fixture.save("bind.skl", duplicate.finish());
    const auto duplicates = boarder::inspect_pose(game, "rider.txt", "bind.skl", 0);
    point(duplicates.at("lods").at(1).at("positions").at(0), 1, 0, 0);
    fixture.save("bind.skl", clip(true));

    auto invalid = skin(1);
    invalid.part("coarse", 1); invalid.influence(1, 0, 0);
    fixture.save("coarse.skn", invalid.finish());
    reject([&] { pose(0); }, "Missing skin bone");

    // In the model viewer the lower LODs are not requested. Even with a
    // broken coarse override the configured LOD0 must still work.
    boarder::PoseSampler high_detail(game, "rider.txt", "move.skl");
    auto invalid_helpers = skin(3);
    for (const auto* name : {"point_lfoot", "point_rfoot", "point_board_triangle"}) {
        invalid_helpers.part(name, 1);
        invalid_helpers.influence(2, 0, 0);
    }
    fixture.save("helpers.skn", invalid_helpers.finish());
    boarder::PoseSampler detached(game, "rider.txt", "move.skl");
    reject([&] { detached.sample(0); }, "Degenerate board");
    reject([&] { detached.sample(0); }, "Degenerate board");

    File one_key;
    one_key.name("BONE"); one_key.word(1); one_key.number(0);
    one_key.name("SIGN"); one_key.name("root"); one_key.name("scene");
    one_key.word(1); one_key.word(1);
    for (int i = 0; i < 7; ++i) one_key.number(0);
    fixture.save("move.skl", one_key.finish());
    reject([&] { boarder::PoseSampler bad(game, "rider.txt", "move.skl"); }, "at least two frames");
    fixture.save("body.skn", "");
    const auto cached = high_detail.sample(.875);
    near(cached.positions[0].x, 1.75 + 1.25*c);
    near(cached.positions[0].y, 1.25*s);
    near(cached.board[3].x, 1.75 + 3*c + s);
    near(sampler.sample(.1).positions[0].x, 1.45);
}
} // namespace

int main() {
     try {
         sparse_rig(Fixture{});
         exercise(Fixture{});
         stance_switch(Fixture{});
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
