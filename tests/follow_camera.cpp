#include "follow_camera.hpp"
#include <array>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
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
}

void check_sparse_camera() {
    // With only a lateral setback authored, the target stays on the rider
    // and the view immediately follows a right-angle turn.
    ChaseCamera camera({{"offset", "{1,0,-2}", {}}});
    const auto start = camera.step({}, {0,0,8}, flat);
    const auto turn = camera.step({}, {8,0,0}, flat);
    check(near(start.eye, {1,0,-2}) && near(turn.eye, {-2,0,-1}) &&
          near(turn.forward, glm::normalize(glm::vec3(2,0,1))) &&
          std::abs(turn.roll - .1f / std::sqrt(5.f)) < 1e-6f, "Sparse chase camera lost its aim or bank");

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

void check_observer_settings() {
    struct Directory {
        fs::path root;
        Directory() {
            auto pattern = (fs::temp_directory_path() / "boarder-camera-XXXXXX").string();
            if (!mkdtemp(pattern.data())) throw std::runtime_error("Cannot create camera fixture");
            root = pattern;
        }
        ~Directory() { std::error_code error; fs::remove_all(root, error); }
    } fixture;
    const auto turn = [](const Installation& game) {
        CameraVelocity velocity(read_observer_settings(game));
        ChaseCamera camera(behind);
        camera.step({1,5,1}, velocity.update({0,0,30}), flat);
        return camera.step({1,5,1}, velocity.update({30,0,0}), flat).forward;
    };
    check(near(turn(Installation(fixture.root)), glm::normalize(glm::vec3(1,0,1))),
          "Missing observer configuration did not keep the default velocity history");

    const auto file = fixture.root / "Data/General/Observer_Config.txt";
    fs::create_directories(file.parent_path());
    std::ofstream(file) << "velocity_filter = .015;";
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
    check(turn.roll == -.4f, "First bank should bypass the zero-history filter and clamp");
    const auto back = camera.step({}, {0,0,8}, flat);
    const auto second_line = glm::normalize(glm::vec3(1,0,4));
    const glm::vec3 second_look((first_look.x + second_line.x) / 2, 0, first_look.z * .75f + second_line.z / 4);
    check(near(back.eye, -2.f * second_line) && near(back.forward, glm::normalize(second_look)),
          "Normalized output fed back into history");
    check(std::abs(back.roll + .2f) < 1e-6f, "Roll was filtered before limiting the bank");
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
    check(lifted.roll == -.4f, "Vertical view did not take the lower bank limit");
    const auto level = camera.step({}, {0,0,8}, flat);
    check(std::abs(level.roll + .3f) < 1e-6f, "Vertical view poisoned subsequent bank filtering");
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
} // namespace

int main() {
    try {
        check_velocity(); check_observer_settings(); check_filters(); check_reversal(); check_geometry();
        check_view_matrix(); check_recording(); check_first_person(); check_sparse_camera();
    }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
