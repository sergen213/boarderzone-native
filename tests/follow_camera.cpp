#include "follow_camera.hpp"
#include <array>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace boarder;
void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
bool near(glm::vec3 actual, glm::vec3 expected) {
    return glm::distance(actual, expected) < 2e-6f;
}

const HeightField flat{4, 4, 1, std::vector<float>(16, 10)};
const Settings behind{{"offset", "{0,0,-2}", {}}, {"target_offset", "{0,0,0}", {}},
                      {"filter_coef_observer", "{1,1,1}", {}}, {"filter_coef_target", "{1,1,1}", {}},
                      {"min_height", ".5", {}}, {"direction_fade", "2.8", {}},
                      {"roll_scale", "-2", {}}, {"roll_max", ".4", {}}, {"filter_coef_roll", ".25", {}}};

void check_first_person() {
    FirstPersonCamera camera(behind);
    const glm::mat3 upright(1);
    const glm::vec3 root{1, 9, 1};
    HeadMarkers markers{{0,-.6f,0}, {0,0,-.1f}, {0,0,.1f}, {0,-.3f,0}};
    const auto update = [&](bool air) {
        camera.update_markers([&] { return markers; });
        return camera.step(root, upright, {0,0,5}, air, flat);
    };
    // The test camera has a two-unit setback in the new look basis.
    const auto ground = update(false);
    check(near(ground.eye, {1,8.4f,-1}) && near(ground.forward, {0,0,1}), "Head origin or view offset");
    markers.head.y = 1;
    for (int i = 1; i < 10; ++i) {
        const auto jump = update(true);
        check(near(jump.eye, {1,8.4f,3}) && near(jump.forward, {0,0,-1}), "Shoulder facing or hidden skin cadence");
    }
    const auto low = update(true);
    check(near(low.eye, {1,9.5f,-1}) && near(low.forward, {0,0,1}), "Head clearance or low-flight override");
    camera.reset();
    markers.head = {.25f,-.6f,0};
    const auto tilted = update(false);
    check(tilted.roll > .18f && tilted.roll < .2f && near(tilted.eye, {1.25f,8.4f,-1}), "Head bank or reset");
    const auto head_up = glm::normalize(glm::vec3(.25f,-1.3f,0));
    check(near(glm::mat3(camera_view_matrix(tilted)) * head_up, {0,1,0}), "Head tilt did not define screen up");
}

void check_sparse_camera() {
    // With only a lateral setback authored, the target stays on the rider
    // and the view immediately follows a right-angle turn.
    ChaseCamera camera({{"offset", "{1,0,-2}", {}}});
    const auto start = camera.step({}, {0,0,8}, flat);
    const auto turn = camera.step({}, {8,0,0}, flat);
    check(near(start.eye, {1,0,-2}) && near(turn.eye, {-2,0,-1}) &&
          near(turn.forward, glm::normalize(glm::vec3(2,0,1))) &&
          std::abs(turn.roll + .1f / std::sqrt(5.f)) < 1e-6f, "Sparse chase camera lost its aim or bank");

    FirstPersonCamera head({{"parent_bone", "fps", {}}});
    head.update_markers([] { return HeadMarkers{{0,-.5f,0}, {}, {}, {}}; });
    const auto pose = head.step({1,10,1}, glm::mat3(1), {0,0,5}, false, flat);
    check(near(pose.eye, {1,9,1}) && near(pose.forward, {0,0,1}),
          "Head-only camera did not use the animated eye and one-unit ground clearance");
    // A 25-unit drop already exceeds the 20-unit pitch ramp. A four-unit
    // vertical velocity contributes one full unit, not an extrapolated 1.25.
    const auto airborne = head.step({1,-14.5f,1}, glm::mat3(1), {0,4,5}, true, flat);
    check(near(airborne.forward, glm::normalize(glm::vec3(0,1,1))),
          "Airborne head camera extrapolated pitch past the height limit");
}

void check_velocity() {
    ChaseCamera camera(behind);
    CameraVelocity velocity({{"velocity_filter", ".025", {}}});
    const auto step = [&](glm::vec3 sample) { return camera.step({}, velocity.update(sample), flat); };
    // Initially [3,0] in the two-element ring. At mean speed 1.5 the
    // weights become 2.25 and -1.25, not a saturating linear fade.
    const auto first = step({3,0,0});
    check(near(first.forward, glm::normalize(glm::vec3(3.375f,0,-1.25f))), "Incorrect low-speed extrapolation");
    check(near(step({3,0,0}).forward, {1,0,0}), "Velocity history not accumulated");
    check(near(step({0,0,4}).forward, glm::normalize(glm::vec3(9.375f,0,7.25f))), "Incorrect history rollover");
    camera.reset();
    velocity.reset();
    check(near(step({0,0,0}).forward, {0,0,1}), "Reset retained a moving rider's direction");
    step({8,0,0});
    step({0,0,0});
    check(near(step({0,8,0}).forward, {1,0,0}), "Vertical motion discarded last safe direction");
}

void check_velocity_restore() {
    const Settings settings{{"velocity_filter", ".045", {}}};
    CameraVelocity ring(settings);
    for (const float x : {0.f, 0.f, 3.f, 0.f, 1e20f, -1e20f}) ring.update({x,0,0});

    CameraVelocity restored(settings);
    check(restored.restore(ring.history()) == glm::vec3(.75f,0,0) &&
          restored.update({7,0,0}) == glm::vec3(1.75f,0,0) &&
          restored.update({1,0,0}) == glm::vec3(2,0,0),
          "Velocity restore lost physical summation order or the next overwrite");

    const auto rejects = [&](const CameraVelocityHistory& history) {
        try {
            restored.restore(history);
        } catch (const std::runtime_error&) {
            return true;
        }
        return false;
    };
    check(rejects({std::vector<glm::vec3>(5, glm::vec3(0)), 0}) &&
          rejects({{glm::vec3(0)}, 0}) &&
          rejects({std::vector<glm::vec3>(4, glm::vec3(0)), 4}) &&
          rejects({{glm::vec3(std::numeric_limits<float>::infinity())}, 1}),
          "Velocity restore accepted an invalid filter snapshot");
}

struct CameraFixture {
    fs::path root;
    CameraFixture() {
        auto pattern = (fs::temp_directory_path() / "boarder-camera-XXXXXX").string();
        if (!mkdtemp(pattern.data())) throw std::runtime_error("Cannot create camera fixture");
        root = pattern;
    }
    ~CameraFixture() { std::error_code error; fs::remove_all(root, error); }

    void save(std::string_view path, std::string_view bytes) const {
        const auto file = root / path;
        fs::create_directories(file.parent_path());
        std::ofstream output(file, std::ios::binary);
        output.exceptions(std::ios::badbit | std::ios::failbit);
        output << bytes;
    }
};

void check_observer_settings() {
    const CameraFixture fixture;
    const auto turn = [](const Installation& game) {
        CameraVelocity velocity(read_observer_settings(game));
        ChaseCamera camera(behind);
        camera.step({1,5,1}, velocity.update({0,0,30}), flat);
        return camera.step({1,5,1}, velocity.update({30,0,0}), flat).forward;
    };
    check(near(turn(Installation(fixture.root)), glm::normalize(glm::vec3(1,0,1))),
          "Missing observer configuration did not keep the default velocity history");

    constexpr auto config = "Data/General/Observer_Config.txt";
    const auto file = fixture.root / config;
    fixture.save(config, "velocity_filter = .015;");
    const Installation game(fixture.root);
    check(near(turn(game), {1,0,0}), "Authored velocity history did not override the defaults");

    const auto reject = [&](const char* message) {
        try { turn(game); }
        catch (const std::runtime_error&) { return; }
        throw std::runtime_error(message);
    };
    std::ofstream(file) << "velocity_filter {";
    reject("Malformed observer configuration fell back to defaults");
    fs::remove(file);
    fs::create_directory(file);
    reject("Observer configuration I/O error fell back to defaults");
}

void check_filters() {
    auto settings = behind;
    settings[2].value = "{.25,1,.5}";
    settings[3].value = "{.5,1,.25}";
    ChaseCamera camera(settings);
    camera.step({}, {0,0,8}, flat);
    const auto turn = camera.step({}, {8,0,0}, flat);
    const auto first_line = glm::normalize(glm::vec3(1,0,2));
    const glm::vec3 first_look(first_line.x / 2, 0, .75f + first_line.z / 4);
    check(near(turn.eye, -2.f * first_line) && near(turn.forward, glm::normalize(first_look)),
          "Observer and target filters applied to wrong vectors");
    check(turn.roll == .4f, "First bank should bypass the zero-history filter and clamp");
    const auto back = camera.step({}, {0,0,8}, flat);
    const auto second_line = glm::normalize(glm::vec3(1,0,4));
    const glm::vec3 second_look((first_look.x + second_line.x) / 2, 0, first_look.z * .75f + second_line.z / 4);
    check(near(back.eye, -2.f * second_line) && near(back.forward, glm::normalize(second_look)),
          "Normalized output fed back into history");
    check(std::abs(back.roll - .2f) < 1e-6f, "Roll was filtered before limiting the bank");
}

void check_reversal() {
    auto settings = behind;
    settings[2].value = "{.5,.5,.5}";
    ChaseCamera camera(settings);
    const auto start = camera.step({}, {0,0,8}, flat);
    // Opposite observer directions cancel. G 100137af keeps the last
    // world-space eye, even if the rider has moved in the meantime.
    const auto stopped = camera.step({1,0,0}, {0,0,-8}, flat);
    check(stopped.eye == start.eye && near(stopped.forward, glm::normalize(glm::vec3(1,0,2))),
          "Cancelled observer did not hold its eye and retarget the moving rider");
    const auto resumed = camera.step({1,0,0}, {8,0,0}, flat);
    check(near(resumed.eye, {-1,0,0}), "Cancelled observer retained a stale direction");

    // Clearance is applied before the cancellation check. A lift creates
    // a nonzero offset, so the camera now moves directly above the rider.
    camera.reset();
    camera.step({}, {0,0,8}, flat);
    const auto lifted = camera.step({2,10,2}, {0,0,-8}, flat);
    check(near(lifted.eye, {2,8,2}) && near(lifted.forward, {0,1,0}),
          "Terrain did not rescue a cancelled observer before radius restoration");
    check(lifted.roll == .4f, "Vertical view did not take the lower observer roll limit");
    const auto level = camera.step({}, {0,0,8}, flat);
    check(std::abs(level.roll - .3f) < 1e-6f, "Vertical view poisoned subsequent bank filtering");
}

void check_geometry() {
    ChaseCamera camera(behind);
    const glm::vec3 rider(2,10,2);
    const auto pose = camera.step(rider, {0,0,8}, flat);
    const auto expected = glm::normalize(glm::vec3(0,.5f,2));
    check(near(pose.eye, rider - 2.f * expected) && near(pose.forward, expected),
          "Terrain lift must precede restoring the orbit radius");

    // At a knot the float 1/6, 2/3, 1/6 weights leave an extra 2^-15
    // on the final sum at height 1024. The display spline would lose it.
    const HeightField high{4, 4, 1, std::vector<float>(16, 1024)};
    const glm::vec3 high_rider(2,1024,4);
    const auto knot = camera.step(high_rider, {0,0,8}, high);
    const auto corrected = glm::normalize(glm::vec3(0,.5f - 0x1p-15f,2));
    check(near(knot.eye, high_rider - 2.f * corrected), "Chase clearance did not use the rounded collision height");
    auto settings = behind;
    settings[0].value = "{1,-1,-2}";
    settings[1].value = "{0,-1,1}";
    ChaseCamera sloped(settings, 1.5f);
    const auto incline = sloped.step({}, {0,3,4}, flat);
    check(near(incline.eye, {1,-2.6f,-1.8f}) && near(incline.forward, glm::normalize(glm::vec3(-1,2.4f,3.2f))),
          "Offsets did not use the sloping right/down/forward frame");
}

void check_chase_bank() {
    // The level right axis sees 3/5 of the travel direction. The original
    // observer stores +0.3 radians and turns camera right towards level up.
    ChaseCamera camera({{"offset", "{3,-12,-4}", {}}, {"roll_scale", ".5", {}}});
    const auto pose = camera.step({}, {0,0,8}, flat);
    const glm::mat3 view(camera_view_matrix(pose));
    const auto right = glm::vec3(4,0,3) / 5.f;
    const auto up = glm::vec3(-36,-25,48) / 65.f;
    const auto forward = glm::vec3(-3,12,4) / 13.f;
    const float c = std::cos(.3f), s = std::sin(.3f);
    check(near(view * right, {c,-s,0}) && near(view * up, {s,c,0}) && near(view * forward, {0,0,-1}),
          "Chase view did not invert the observer's local bank on a pitched bearing");
}

void check_view_matrix() {
    ChasePose pose{{0,0,0}, glm::normalize(glm::vec3(.051f, -.326f, .944f)), -.23f};
    const auto near_origin = camera_view_matrix(pose);
    pose.eye = {734.6704f, -455.3112f, 238.3345f};
    const auto translated = camera_view_matrix(pose);
    check(glm::mat3(translated) == glm::mat3(near_origin), "Eye translation changed the camera basis");
    check(glm::length(translated * glm::vec4(pose.eye, 1) - glm::vec4(0,0,0,1)) < .0002f,
          "View matrix did not place the eye at the origin");

    const auto banked = camera_view_matrix({{}, {0,0,1}, float(std::acos(0.))});
    check(near(glm::vec3(banked * glm::vec4(1,0,0,0)), {0,1,0}) &&
          near(glm::vec3(banked * glm::vec4(0,-1,0,0)), {-1,0,0}) &&
          near(glm::vec3(banked * glm::vec4(0,0,1,0)), {0,0,-1}),
          "Positive bank must rotate screen axes while forward remains negative view Z");
}

void check_recording() {
    const std::array<TrackPoint, 5> points{{{0,0,0}, {0,0,.1f}, {.1f,0,.1f}, {.2f,0,.1f}, {.2f,0,.2f}}};
    const Settings history{{"velocity_filter", ".025", {}}};
    RecordedChaseCamera camera(points, flat, behind, history);
    const auto turn = camera.sample(1);
    const auto next = camera.sample(2);
    check(near(turn.forward, glm::normalize(glm::vec3(1,0,1))) && near(next.forward, {1,0,0}),
          "Recording did not use the forward 100 Hz difference");
    const auto between = camera.sample(1.25);
    check(near(between.eye, glm::mix(turn.eye, next.eye, .25f)) &&
          near(between.forward, glm::normalize(glm::mix(turn.forward, next.forward, .25f))),
          "Sub-tick presentation changed the tick filter");
    check(camera.sample(1).eye == turn.eye, "Backward sample inside cached interval changed history");
    const auto end = camera.sample(100);
    check(near(end.forward, {0,0,1}), "Last point velocity read beyond recording");
    check(camera.sample(1.25).eye == between.eye && camera.sample(4).eye == end.eye,
          "Rewinding did not rebuild deterministic history");
}

void make_head_rig(const CameraFixture& fixture) {
    fixture.save("data/characters/player_types.txt", R"(
        player { player_config_file="rider.txt"; bone_config_file="bones.txt"; mesh_config_file="skin.txt"; };
    )");
    fixture.save("rider.txt", "uniform_scale=1;");
    fixture.save("skin.txt", R"(skin { skin_file="head.skn"; skin_name="body"; };)");
    constexpr std::array handles{"point_lfoot", "point_rfoot", "point_board_triangle",
                                 "point_head", "point_lshoulder", "point_rshoulder", "point_spine3"};
    std::string rig = R"(
        bone_config { def_skl="head.skl"; info_skin="head.skn"; };
        sequence_data { seq { handle="canting_down0"; filename="head.skl"; }; };
        info_skin {
    )";
    for (std::string_view handle : handles)
        rig += "skin_point { handle=\"" + std::string(handle) + "\"; };";
    fixture.save("bones.txt", rig + "};");

    std::string asset;
    const auto word = [&](std::uint32_t value) {
        for (unsigned i = 0; i < 4; ++i) asset.push_back(static_cast<char>(value >> (8 * i)));
    };
    const auto number = [&](float value) { word(std::bit_cast<std::uint32_t>(value)); };
    const auto name = [&](std::string_view value) { asset += value; asset.push_back('\0'); };
    const auto finish = [&](std::string_view path) {
        name("SIGN"); name("SIGN"); fixture.save(path, asset); asset.clear();
    };
    name("BONE"); word(1); number(1);
    name("SIGN"); name("root"); name("scene"); word(2); word(1);
    for (float time : {0.f, 1.f}) {
        number(time);
        for (unsigned i = 0; i < 6; ++i) number(0);
    }
    finish("head.skl");

    name("SKIN"); word(handles.size() + 1); word(1);
    word(0); name("root");
    const auto point = [&](std::string_view label, glm::vec3 offset) {
        name("SIGN"); name(label); word(1);
        word(0); number(offset.x); number(offset.y); number(offset.z); number(1); word(0);
    };
    point("body", {});
    constexpr std::array<glm::vec3, handles.size()> offsets{{
        {-1,0,1}, {1,0,1}, {0,0,-1}, {.375f,-.75f,.25f}, {-.2f,-.4f,.1f}, {.2f,-.4f,-.1f}, {0,-.3f,0}
    }};
    for (std::size_t i = 0; i < handles.size(); ++i) point(handles[i], offsets[i]);
    finish("head.skn");
}

void check_recorded_head_seek() {
    const CameraFixture fixture;
    make_head_rig(fixture);
    const Installation game(fixture.root);
    constexpr std::size_t count = 24;
    std::vector<ReplayAnimation> frames(count);
    // The scene reflection changes the raw markers without changing root motion.
    // At a refresh tick, the target clip differs from the current clip.
    for (const auto tick : {1, 10, 21}) frames[tick].flip_output_z = true;
    PoseSampler sampler(game, "rider.txt", std::move(frames));
    Trajectory track;
    track.no_contact.resize(count);
    for (std::size_t i = 0; i < count; ++i) {
        track.points.push_back({i >= 10 && i <= 20 ? 32.f : 1.f, 2.f, 1.f + float(i) / 8.f});
        track.orientations.push_back(i < 10 ? glm::mat3(.8f,.6f,0, -.6f,.8f,0, 0,0,1) :
            i <= 20 ? glm::mat3(0,0,-1, 0,1,0, 1,0,0) : glm::mat3(1));
    }
    const Settings head{{"filter_coef_observer", "{.5,.5,.5}", {}}, {"filter_coef_target", "{.25,.25,.25}", {}}};
    const Settings observer{{"velocity_filter", ".035", {}}};
    FirstPersonCamera reference(head);
    CameraVelocity velocity(observer);
    std::array<ChasePose, count> expected;
    const std::array markers{sampler.recorded_head_markers(1), sampler.recorded_head_markers(11),
                             sampler.recorded_head_markers(21)};
    check(!near(markers[0].head, markers[1].head), "Fixture does not distinguish held and refreshed markers");
    for (std::size_t i = 0; i < count; ++i) {
        reference.set_markers(markers[i / 10]);
        const auto& p = track.points[i];
        expected[i] = reference.step({p.x,p.y,p.z}, track.orientations[i],
                                     velocity.update(replay_velocity(track.points, i)), false, flat);
    }

    RecordedChaseCamera camera(track, sampler, flat, head, observer);
    const auto check_tick = [&](std::size_t i) {
        const auto pose = camera.sample(double(i));
        const auto& want = expected[i];
        check(pose.eye == want.eye && pose.forward == want.forward && pose.roll == want.roll,
              "Recorded head seek changed the named tick's root, bearing, bank, or marker phase");
    };
    const auto check_midpoint = [&](std::size_t i) {
        const auto pose = camera.sample(double(i) + .5);
        check(near(pose.eye, glm::mix(expected[i].eye, expected[i + 1].eye, .5f)),
              "Classic recorded head stopped blending a fractional camera sample");
    };
    for (const auto cut : {9u, 20u}) {
        check_midpoint(cut - 1);
        check_tick(cut);       // Enhanced presents this exact tick throughout the cut.
        check_midpoint(cut);  // Classic preview samples across the cut.
        check_tick(cut);       // Recover the complete held pose after previewing the far side.
        check_tick(cut + 1);
        check_midpoint(cut + 1);
        check_tick(cut);       // Both cached poses are now after the requested tick.
        check_tick(cut + 1);
    }
    check_tick(count - 1);
    for (const auto cut : {20u, 9u}) {
        check_tick(cut + 1);
        check_tick(cut);
        check_tick(cut - 1);
        check_midpoint(cut);
        check_tick(cut + 1);
    }
}

void check_recorded_reversal() {
    const std::array<TrackPoint, 4> points{{{0,0,0}, {0,0,.1f}, {0,0,0}, {0,0,.1f}}};
    RecordedChaseCamera camera(points, flat, behind, {{"velocity_filter", ".011", {}}});
    const auto before = camera.sample(1);
    const auto after = camera.sample(2);
    check(before.forward.z < -.99f && after.forward.z > .99f, "One-tick camera reversal lost a bearing");

    // Just above halfway in double, but exactly halfway at the recorder's
    // binary32 cursor. The adjacent views' directions cancel at that sample.
    constexpr double cursor = 1.5 + 0x1p-24;
    (void)camera.sample(3);
    const auto midpoint = camera.sample(cursor);
    check(near(midpoint.eye, glm::mix(before.eye, after.eye, .5f)) &&
          near(midpoint.forward, before.forward), "Recorded reversal did not hold a finite midpoint bearing");
    (void)camera.sample(0);
    const auto again = camera.sample(1.5);
    check(again.eye == midpoint.eye && again.forward == midpoint.forward && again.roll == midpoint.roll,
          "Recorded reversal depended on seek order");
}
} // namespace

int main() {
    try {
        check_velocity(); check_velocity_restore(); check_observer_settings(); check_filters(); check_reversal(); check_geometry();
        check_view_matrix(); check_chase_bank(); check_recording(); check_recorded_reversal(); check_first_person(); check_sparse_camera();
        check_recorded_head_seek();
    }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
