#include "fence_layout.hpp"
#include "ride_recovery.hpp"
#include "rider_config.hpp"

#include <cmath>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>

namespace {
using namespace boarder;
constexpr RideStartTuning tuning{50, 3.5f, 1.1f};
const RideSpawn spawn{{3, 50, 5}, {1, 0, 0}};

void check(bool ok, const char* reason) {
    if (!ok) throw std::logic_error(reason);
}

void ground_curve() {
    const GroundSpline pair({{0, 40, 0}, {6, -30, 0}});
    check(pair.sample(-1) == glm::vec3(1, 0, 0) && pair.sample(-.5f) == glm::vec3(5, 0, 0) &&
          pair.sample(pair.end()) == glm::vec3(6, 0, 0), "Negative parameter or repeated end knots");

    const GroundSpline slow({{0, 100, 64}, {0, 0, 64}, {0, 0, 64}, {0, 0, 65}});
    check(slow.sample(.01f) == slow.sample(0) && slow.normal(0).x < -.999f,
          "Coincident samples must widen the chord before taking tangent cross +Y");
    const GroundSpline flat({{0, 0, 0}, {0, 9, 0}});
    check(flat.tangent(0) == glm::vec3(1, 0, 0) && flat.normal(0) == glm::vec3(0, 0, 1),
          "A collapsed horizontal section must face +X");
}

void panel_advance() {
    const GroundSpline line({{0, 50, 0}, {6, -50, 0}, {12, 100, 0}, {18, 0, 0}});
    check(line.advance(.5f, 0) == 0 && line.advance(0, .031f) == .01f &&
          line.advance(.5f, -.031f) == (.5f - .005f - .005f) - .5f,
          "Panel spacing must accumulate whole signed parameter steps, ignoring elevation");
    check(line.advance(0, -1) == -.005f && line.advance(-1, -1) == 0,
          "Backward traversal must step below zero before stopping");
    const float tail = line.advance(line.end(), 1);
    check(line.end() == 3 && tail >= 1 && tail < 1.006f && line.advance(4, 1) == 0,
          "The last panel must be allowed to advance beyond the panel start limit");

    const GroundSpline fold({{0, 0, 0}, {6, 0, 0}, {0, 0, 0}, {6, 0, 0}, {0, 0, 0}});
    // From x=4 to x=2 and back to x=3. A single chord never spans three units here.
    const float step = fold.advance(0, 3);
    check(step > 1.49f && step < 1.51f, "Panel distance must follow bends in the spline");
}

void fence_tail() {
    const HeightField flat{32, 32, 1, std::vector<float>(32 * 32)};
    const auto single = parse_settings("fence", R"(
        control_points = {{10,0,14}};
        location_offset = {0,0,0};
        width = 2; height = 2; depth = 1;
        trimesh_idx_list = "28";
    )");
    check(!FenceLayout(single, flat, glm::vec3(0)).more(), "A single editor point generated a fence");
    auto placement = parse_settings("fence", R"(
        control_points = {{0,0,0},{6,0,0},{12,0,0},{18,0,0}};
        location_offset = {1,2,3};
        width = 1; height = 2; depth = 3;
        trimesh_idx_list = "10,11";
    )");
    FenceLayout layout(placement, flat, glm::vec3(0));
    std::uint32_t random = 1;
    const FencePanel overlap{0, 1, -1.5f, false};
    check(layout.place(overlap, random) && layout.index() == 11, "A negative gap stopped a multi-panel fence early");
    const auto point = layout.transform({0, -2, 1});
    check(point.x == 7 && point.y == -2 && std::abs(point.z - 6) < .001f, "Panel axes or offset changed");
    check(!layout.place(overlap, random), "An overlapping fence repeated without forward progress");
}

void without_spline() {
    HeightField slope{32, 32, 1, std::vector<float>(32 * 32)};
    for (unsigned i = 0; i < slope.heights.size(); ++i) slope.heights[i] = float(i / slope.columns);
    auto ride = start_downhill(slope, start_body(slope, spawn, tuning));
    ride.body.position = {11, 80, 8};
    ride.body.angular_momentum = {1, 2, 3};
    ride.motion.no_contact = false;
    ride.motion.smoothed_acceleration = {4, 5, 6};
    RideRecovery recovery(spawn);
    recovery.observe({}, ride.body.position);
    recovery.queue(RecoveryCause::fall);
    check(recovery.apply(ride, slope, tuning, true), "Fall was not consumed");
    check(ride.body.position.x == 11 && ride.body.position.z == 8 && ride.body.position.y < 8 &&
          ride.body.rotation[2] > .99f && ride.velocity.linear.x < -3.49f && ride.motion.speed == -3.5f,
          "Unmarked fall must keep the current heading, reverse only speed and resample terrain");
    check(ride.motion.no_contact && ride.body.angular_momentum == glm::vec3(0) &&
          ride.motion.smoothed_acceleration == glm::vec3(0), "Stale contact or load survived recovery");
    check(!recovery.apply(ride, slope, tuning, false), "Recovery repeated without a request");
    recovery.queue(RecoveryCause::manual);
    recovery.apply(ride, slope, tuning, false);
    check(ride.body.position.x == 3 && ride.body.position.z == 5 && ride.velocity.linear.z > 2 &&
          std::abs(ride.velocity.linear.x) < .01f, "Manual return before first marker must project world down");
}

void safety_fences() {
    struct Fixture {
        fs::path root = fs::temp_directory_path() / ("boarderzone-recovery-" + std::to_string(std::random_device{}()));
        Fixture() { check(fs::create_directory(root), "Cannot create recovery fixture"); }
        ~Fixture() { std::error_code error; fs::remove_all(root, error); }
    } fixture;
    fs::create_directories(fixture.root / "Data/General");
    const auto classes = fixture.root / "Data/General/Object_Classes.txt";
    std::ofstream(classes) << "Safety_Spline_Class { editor_fence_idx = 100; };";
    std::ofstream(fixture.root / "object_data.txt") << R"(
        Fence { safety_spline = 1; };
        Fence { safety_spline = 1; control_points = {}; };
        Fence { safety_spline = 1; control_points = {{12,0,2}}; };
        Object { safety_spline = 1; control_points = {{12,0,2},{12,0,4}}; };
        Fence { control_points = {{12,0,2},{12,0,4}}; };
        fEnCe { safety_spline = 1; location_offset = {5,0,-8};
                control_points = {{12,90,8},{16,90,8},{20,90,8},{24,90,8}}; };
        Fence { safety_spline = 1; control_points = {{12,0,8},{8,0,8},{4,0,8},{0,0,8}}; };
    )";
    const Installation game(fixture.root);
    const HeightField flat{32, 32, 1, std::vector<float>(32 * 32)};
    const auto recover = [&](const auto& paths, float x, float z) {
        auto ride = start_downhill(flat, start_body(flat, spawn, tuning));
        RideRecovery recovery(spawn);
        recovery.observe(paths, {x, 0, z});
        recovery.queue(RecoveryCause::fall);
        recovery.apply(ride, flat, tuning, false);
        return ride;
    };
    check(recover(read_recovery_paths(game, "course.txt"), 12, 8).body.position.x == 3,
          "Missing scale expanded a zero-width safety strip");

    std::ofstream(classes) << "Player { };";
    check(recover(read_recovery_paths(game, "course.txt"), 12, 8).body.position.x == 3,
          "An absent safety class did not retain the initial zero search margin");

    std::ofstream(classes) << "Safety_Spline_Class { scale = 2; };"
                              "Safety_Spline_Class { scale = 12; };";
    const auto paths = read_recovery_paths(game, "course.txt");
    const auto ride = recover(paths, 12, 2);
    // Both curves reach (12,8) at parameter -3. The earlier curve faces
    // +X, despite its higher control points. The isolated knot is closer.
    check(ride.body.position.x == 12 && ride.body.position.z == 8 && ride.velocity.linear.x > 3.49f,
          "The lower edge must select the first tied safety fence, ignoring empty bounds and elevation");
    check(recover(paths, 12, 14).body.position.x == 3, "The upper edge of the safety strip must be excluded");

    std::ofstream(fixture.root / "Data/Detail_Config.txt")
        << "object_location_offset_x = 4.25; object_location_offset_z = 15.5;";
    const auto shifted = read_recovery_paths(Installation(fixture.root), "course.txt");
    const auto moved = recover(shifted, 16.25f, 17.5f);
    check(moved.body.position.x == 16.25f && moved.body.position.z == 23.5f && moved.velocity.linear.x > 3.49f,
          "Global placement must translate both the safety strip and its projected restart point");
    check(recover(shifted, 12, 8).body.position.x == 3, "Untranslated safety strip survived the global offset");
}

void history() {
    const HeightField flat{32, 32, 1, std::vector<float>(32 * 32)};
    const RecoveryPath paths[]{
        {{{4, 0, 1}, {4, -100, 6}, {4, 50, 11}, {4, 0, 16}, {4, 0, 21}}, 6},
        {{{14, 0, 1}, {14, 0, 6}, {14, 0, 11}, {14, 0, 16}, {14, 0, 21}}, 6}};
    auto ride = start_downhill(flat, start_body(flat, spawn, tuning));
    RideRecovery recovery(spawn);
    recovery.observe(paths, {4, 0, 7});
    auto recover = [&](RecoveryCause cause) {
        recovery.queue(cause);
        recovery.apply(ride, flat, tuning, true);
        check(ride.body.rotation[8] < -.99f && ride.velocity.linear.z > 3.49f && ride.motion.speed == -3.5f,
              "Switch stance must negate both spline heading and speed");
    };
    for (int i = 1; i < 10; ++i) recovery.observe(paths, {14, 0, 12});
    recover(RecoveryCause::manual);
    check(std::abs(ride.body.position.z - 7) < .01f, "Updated the marker before the tenth tick");
    recovery.observe(paths, {14, 0, 12});
    recover(RecoveryCause::fall);
    check(std::abs(ride.body.position.x - 4) < .01f && std::abs(ride.body.position.z - 12) < .01f,
          "Cached path was not advanced independently of its bounds");
    for (int i = 11; i <= 50; ++i) recovery.observe(paths, {14, 0, 12});
    recover(RecoveryCause::manual);
    const auto saved = ride.body.position;
    check(std::abs(saved.x - 14) < .01f, "Did not reconsider both paths on tick fifty");
    for (int i = 51; i < 100; ++i) recovery.observe(paths, {14, 0, 12});
    ride.body.position = {25, 0, 20};
    recovery.observe(paths, ride.body.position);
    recover(RecoveryCause::fall);
    check(ride.body.position == saved, "A failed full search discarded the last safe marker");
    for (int i = 101; i <= 110; ++i) recovery.observe(paths, {4, 0, 7});
    recover(RecoveryCause::fall);
    check(std::abs(ride.body.position.x - 4) < .01f, "A failed full search kept the stale path until tick 150");
}

void installed(const Installation& game) {
    // US Village Easy Night, Akiko. The last decimated projection uses the
    // end of step 580. Compare the next 11 -> 1 transition at step 585 before
    // speed compensation changes momentum, not a replay or the next contact.
    constexpr auto course = "data/levels/village/tracks/easy/resource_config.txt";
    const auto terrain = read_terrain(game, course);
    const auto paths = read_recovery_paths(game, course);
    const auto start = read_solo_spawn(game, course);
    const auto akiko = read_start_tuning({game, "data/characters/akiko/plrcnf.txt"});
    auto ride = start_downhill(terrain, start_body(terrain, start, akiko));
    RideRecovery recovery(start);
    recovery.observe(paths, {734.283081f, -450.755096f, 254.041992f});
    ride.body.position = {734.283081f, -450.754578f, 254.044800f};
    recovery.queue(RecoveryCause::fall);
    recovery.apply(ride, terrain, akiko, false);
    check(ride.body.position == glm::vec3(731.230347f, -452.008820f, 253.353806f), "Village fall reset position");
    check(ride.body.rotation == RideBasis{.991558671f, .010822678f, -.129206166f, 0, .996510267f, .083470553f,
                                         .129658639f, -.082765952f, .988098443f}, "Village fall reset orientation");
    check(ride.velocity.linear == glm::vec3(-.452221572f, .292146921f, 3.45834446f) &&
          ride.motion.speed == 3.5f && ride.motion.no_contact, "Village fall reset velocity or contact");
}
} // namespace

int main(int argc, char** argv) try {
    ground_curve();
    panel_advance();
    fence_tail();
    without_spline();
    safety_fences();
    history();
    for (int i = 1; i < argc; ++i) installed(Installation(argv[i]));
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
