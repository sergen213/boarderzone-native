#include "start_body.hpp"
#include "board_config.hpp"
#include "ride_balance.hpp"
#include "ride_dispatch.hpp"
#include "rider_config.hpp"
#include "trajectory.hpp"

#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;

void check(bool ok, const char* reason) {
    if (!ok) throw std::logic_error(reason);
}

void synthetic() {
    const HeightField flat{8, 8, 1, std::vector<float>(64, 7)};
    const RideStartTuning tuning{48, 5, 1.25f};
    const auto start = start_body(flat, {{3, 99, 4}, {3, 2, 4}}, tuning);
    // The spline weights and row sums are rounded independently.
    check(start.body.position.x == 3 && start.body.position.z == 4 &&
          std::abs(start.body.position.y - 5.75f) < 1e-6, "Start used authored Y instead of terrain clearance");
    check(std::abs(start.velocity.linear.x - 3) < 1e-5 && start.velocity.linear.y == 0 &&
          std::abs(start.velocity.linear.z - 4) < 1e-5, "Heading was not projected onto flat terrain");
    check(std::abs(start.body.momentum.x - 144) < 1e-4 && std::abs(start.body.momentum.z - 192) < 1e-4 &&
          start.body.angular_momentum == glm::vec3(0) && start.velocity.angular == glm::vec3(0),
          "Initial momentum is not forward-only");
    check(std::abs(start.inertia[0] - 14.45f) < 2e-6 && std::abs(start.inertia[4] - 4.58f) < 2e-6 &&
          std::abs(start.inertia[8] - 13.25f) < 2e-6, "Body-axis inertia mismatch");
    for (int i : {0, 4, 8})
        check(std::abs(start.inertia[i] * start.body.inverse_inertia[i] - 1) < 2e-7,
              "Inertia inverse mismatch");

    // The projected forward direction on y = x + z has the ratio (-1,1,2).
    const auto r = start_rotation({.57735027f, -.57735027f, .57735027f}, {0, 0, 1});
    check(r[3] == 0 && r[0] > 0 && r[4] > 0 && std::abs(r[2] + .40824829f) < 1e-6 &&
          std::abs(r[5] - .40824829f) < 1e-6 && std::abs(r[8] - .81649658f) < 1e-6,
          "Sloped heading or roll correction mismatch");
    const auto reset = reset_body(flat, {{2, 8, 6}, r}, tuning);
    check(reset.body.position.x == 2 && reset.body.position.z == 6 &&
          std::abs(reset.body.position.y - 5.75f) < 1e-6 && reset.velocity.linear.y == 0 &&
          reset.velocity.linear.x < 0 && std::abs(reset.velocity.linear.z + 2 * reset.velocity.linear.x) < 1e-5,
          "Reset did not reproject the saved forward column onto the new surface");
    const glm::vec3 up(0, -1, 0);
    check(start_rotation(up, {0x1p-14f, 0, 0x1p-13f}) == start_rotation(up, {1, 0, 2}),
          "Short authored heading rejected before projection");
    for (const auto direction : {glm::vec3(0), glm::vec3(0, 1, 0), glm::vec3(0, 1, 0x1p-13f)}) {
        try { start_rotation(up, direction); }
        catch (const std::runtime_error&) { continue; }
        throw std::logic_error("Accepted a degenerate projected start direction");
    }
}

struct Fixture {
    fs::path root;
    Fixture() {
        auto pattern = (fs::temp_directory_path() / "boarder-grid-XXXXXX").string();
        if (!mkdtemp(pattern.data())) throw std::runtime_error("Cannot create grid fixture");
        root = pattern;
    }
    ~Fixture() { std::error_code error; fs::remove_all(root, error); }
};

void launch_settings() {
    const Fixture fixture;
    const auto directory = fixture.root / "data/characters";
    fs::create_directories(directory);
    const auto general = directory / "plrgencnf.txt";
    std::ofstream(general) <<
        "player_init_speed=3; player_init_speed=5; Player_init_speed=0;"
        "START_HEIGHT=0; start_height=2;"
        "squat_speed_limit=6; squat_speed_limit=4; squat_control_factor=0.25;"
        "on_air_height_limit=3; on_air_height_limit=1.5;"
        "landing_start_height=4; landing_start_height=2;"
        "halfpipe_reference_speed=12; halfpipe_reference_speed=18; halfpipe_reference_speed_factor=0.01;";
    std::ofstream(directory / "plrcnf.txt") << "mass=60;";
    std::ofstream(fixture.root / "boardcnf.txt") << "speed_compesation_scale=0.5;";
    const Installation game(fixture.root);
    constexpr auto player = "data/characters/plrcnf.txt";
    const RiderConfig config(game, player);
    const auto settings = read_downhill_settings(config, BoardConfig(game, "boardcnf.txt"));
    const HeightField flat{8, 8, 1, std::vector<float>(64, 0)};
    const auto start = start_body(flat, {{4, 0, 4}, {0, 0, 1}}, read_start_tuning(config));
    const auto rider = start_downhill(flat, start);
    check(rider.motion.speed == 5 && rider.motion.clearance == 2,
          "Launch did not use the last exact start speed and height");
    check(settings.impulse.halfpipe_reference_speed == 9 && settings.impulse.halfpipe_reference_speed_factor == .01f,
          "Board compensation must scale the final halfpipe speed but not its factor");

    // Equal starting clearances can only predict a landing via the high branch.
    RideBalance balance;
    update_ride_balance(balance, read_ride_balance_tuning(config), flat, rider.body.position, rider.motion);
    check(balance.ready, "Landing forecast ignored the revised starting height");
    RideInputState keys;
    keys.push = true;
    keys.steering = .5f;
    RideDispatch control;
    const auto frame = dispatch_ride(control, read_ride_dispatch_tuning(config), settings, rider, keys, 1, balance.ready);
    const auto input = ride_controls(settings.controls, keys, rider.motion.speed, frame.entry_state);
    check(frame.state == 7 && input.squatting && input.steering == .125f,
          "First tick ignored the revised air or squat threshold");

    std::ofstream(general) << "start_height=1; start_height=bad; start_height=2;";
    try { read_start_tuning({game, player}); }
    catch (const std::runtime_error&) { return; }
    throw std::logic_error("A later start height hid an invalid assignment");
}

void grid_cases() {
    const Fixture fixture;
    const auto file = fixture.root / "Object_Data.txt";
    constexpr auto course = "resource_config.txt";
    std::ofstream(file) << "Player_Start_Location {loc={5,6,7};};\n"
                           "Start_Point {loc={8,9,10};};\n"
                           "PLAYER_start_location {loc={1,2,3};offset={1,0,-2};quat={1,{0,0.5,0}};};\n"
                           "Player_Start_Location {loc={9,4,3};};\n";
    const Installation game(fixture.root);
    check(read_solo_spawn(game, course).position == glm::vec3(5, 6, 7), "Solo advanced the grid");
    const auto single = read_race_spawns(game, course, 1);
    check(single.size() == 1 && single[0].position == glm::vec3(2, 2, 1) &&
          single[0].direction == glm::vec3(1, 0, .5f), "Race lost marker offset or raw forward column");
    const auto grid = read_race_spawns(game, course, 6);
    const float expected[] = {2, 9, 5, 2, 9, 5};
    check(grid.size() == 6, "Wrong race grid size");
    for (std::size_t i = 0; i < grid.size(); ++i)
        check(grid[i].position.x == expected[i], "Race did not cycle in authored marker order");

    std::ofstream(file) << "Player_Start_Location {loc={3,4,5};};\n";
    for (const auto& spawn : read_race_spawns(game, course, 3))
        check(spawn.position == glm::vec3(3, 4, 5), "Single marker failed to wrap");
    const auto reject = [&](std::size_t count) {
        try { read_race_spawns(game, course, count); }
        catch (const std::runtime_error&) { return; }
        throw std::logic_error("Accepted an invalid grid");
    };
    reject(0);
    reject(7);
    check(read_race_spawns(game, course, 8, RaceGrid::Network).back().position == glm::vec3(3, 4, 5),
          "Final network rider did not wrap to the authored marker");
    std::ofstream(file) << "Start_Point {loc={1,2,3};};\n";
    reject(1);
}

void installed(const Installation& game) {
    constexpr auto course = "data/levels/village/tracks/easy/resource_config.txt";
    const auto grid = read_race_spawns(game, course, 6);
    const float x[] = {732.656f, 731.102f, 729.35f, 727.888f, 726.347f, 724.721f};
    for (std::size_t i = 0; i < 6; ++i)
        check(grid.at(i).position.x == x[i] && grid[i].direction == glm::vec3(0, 0, 1),
              "Village race slot disagrees with authored placement");
    const auto network = read_race_spawns(game, course, 8, RaceGrid::Network);
    check(network.front().position == read_solo_spawn(game, course).position &&
          network[6].position.x == 724.721f && network[7].position.x == 722.926f,
          "Network ordinals do not match the first eight Village markers");
    const auto start = read_start_body(game, course,
                                       "data/characters/akiko/plrcnf.txt", "data/boards/board_1/boardcnf.txt");
    const auto guide = read_trajectory_data(game.require("data/levels/village/tracks/easy/replays/guide.dat"), true);
    const auto p = guide.points.at(0);
    check(start.body.position == glm::vec3(p.x, p.y, p.z) && start.no_contact == bool(guide.no_contact.at(0)),
          "Village start disagrees with guide position or contact state");
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 3; ++col)
            check(start.body.rotation[row * 3 + col] == guide.orientations.at(0)[col][row],
                  "Village start disagrees with guide orientation");
}
} // namespace

int main(int argc, char** argv) {
    try {
        synthetic();
        launch_settings();
        grid_cases();
        for (int i = 1; i < argc; ++i) installed(Installation(argv[i]));
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
