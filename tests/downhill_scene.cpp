#include "halfpipe.hpp"
#include "new_downhill.hpp"
#include "path_report.hpp"
#include "race_timing.hpp"
#include "ride_recovery.hpp"
#include "ride_surface.hpp"
#include "world_config.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>

namespace {
using namespace boarder;
constexpr std::string_view course = "data/levels/first_descent/tracks/easy/resource_config.txt";
constexpr RideStartTuning tuning{50, 3.5f, 1.65f};

void check(bool ok, const char* reason) {
    if (!ok) throw std::runtime_error(reason);
}

struct Fixture {
    fs::path root = fs::temp_directory_path() / ("boarderzone-downhill-scene-" + std::to_string(std::random_device{}()));

    Fixture() { check(fs::create_directory(root), "Cannot create scene fixture"); }
    ~Fixture() { std::error_code error; fs::remove_all(root, error); }

    void write(std::string_view name, std::string_view contents) const {
        const auto path = root / name;
        fs::create_directories(path.parent_path());
        std::ofstream out(path, std::ios::binary);
        out.exceptions(std::ios::badbit | std::ios::failbit);
        out << contents;
        out.close();
    }
};

void complete_race(const std::vector<CourseGate>& gates, const DownhillDesign& design, float x) {
    RaceTiming timer({0, 0, 0, 0, -1}, 2);
    for (const auto& gate : gates) {
        const auto rider = [&](double z) {
            return glm::dvec3(x, design.height(static_cast<float>(z)) - tuning.height, z);
        };
        check(crosses_race_gate(gate, rider(gate.center.z - 1), rider(gate.center.z + 1)),
              "A downhill line within the fenced run missed a race gate");
        const auto stage = static_cast<RaceGate>(gate.stage);
        timer.step({&stage, 1});
    }
    const auto times = timer.results();
    check(timer.phase() == RacePhase::finished && times[0] > 0 && times[1] > times[0] && times[2] > times[1],
          "The authored gates did not award both splits and a finish");
}

void test_scene(const DownhillDesign& design) {
    Fixture fixture;
    fixture.write("data/general/object_classes.txt", "Safety_Spline_Class { scale = 150; };\n");
    const auto directory = course_content_directory(course);
    for (const auto& file : make_downhill(design, directory))
        fixture.write(directory + file.leaf, file.contents);

    const Installation game(fixture.root);
    const auto terrain = read_terrain(game, course);
    const auto grid = read_race_spawns(game, course, 8, RaceGrid::Network);
    for (int lane = 0; lane < 8; ++lane) {
        const auto& slot = grid[lane];
        check(slot.position.x == 263 - 2 * lane && slot.position.z == 112 &&
                  std::abs(slot.position.y - design.height(112)) < .001f,
              "Starting slots overlap, are out of order, or do not sit on the slope");
        check(slot.direction == glm::vec3(0, 0, 1), "A starting slot does not face downhill");
    }
    const auto solo = read_solo_spawn(game, course);
    const auto arcade = read_race_spawns(game, course, 6, RaceGrid::SoloWithOpponents);
    check(solo.position == grid.front().position && arcade.front().position == grid[1].position &&
              arcade.back().position == grid[6].position,
          "Solo or arcade uses the wrong authored grid slot");

    const auto gates = read_course_gates(game.require(directory + "object_data.txt"), terrain);
    const std::array<float, 4> expected_z{120, 120 + design.length / 3.f, 120 + design.length * 2.f / 3,
                                         120.f + design.length};
    check(gates.size() == expected_z.size(), "A necessary timing plane is missing or duplicated");
    for (std::size_t i = 0; i < expected_z.size(); ++i) {
        const auto& gate = gates[i];
        check(gate.stage == i && gate.center.x == 256 && std::abs(gate.center.z - expected_z[i]) < .005 &&
                  std::abs(gate.center.y - design.height(expected_z[i])) < .005 && gate.normal == glm::dvec3(0, 0, 1),
              "An authored timing plane is at the wrong height, distance, or bearing");
    }
    for (const auto& slot : grid) complete_race(gates, design, slot.position.x);
    complete_race(gates, design, 209);
    complete_race(gates, design, 303);

    const auto recovery_paths = read_recovery_paths(game, course);
    for (const float z : {112.f, expected_z.back() + 64}) {
        auto ride = start_downhill(terrain, start_body(terrain, solo, tuning));
        RideRecovery recovery(solo);
        recovery.observe(recovery_paths, {303, design.height(z), z});
        recovery.queue(RecoveryCause::manual);
        check(recovery.apply(ride, terrain, tuning, false) && std::abs(ride.body.position.x - 256) < .005f &&
                  std::abs(ride.body.position.z - z) < 3 && ride.velocity.linear.z > 2,
              "Returning near the fence should put the rider back on the slope, facing downhill");
    }
}
void test_trick_scene(CourseMode mode, std::string_view root) {
    Fixture fixture;
    fixture.write("data/general/object_classes.txt", "Safety_Spline_Class { scale = 150; };\n");
    fixture.write("data/characters/plrgencnf.txt", "hjf_p_factor = -1; hjf_d_factor = -1;\n");
    const DownhillDesign design{DownhillDesign::trick_length, DownhillDesign::trick_grade, mode};
    const std::string config = std::string(root) + "resource_config.txt";
    for (const auto& file : make_downhill(design, root))
        fixture.write(std::string(root) + file.leaf, file.contents);

    constexpr float center = DownhillDesign::center;
    const Installation game(fixture.root);
    const auto terrain = read_terrain(game, config);
    const auto directory = course_content_directory(config);
    const auto& object_file = game.require(directory + "object_data.txt");
    const auto objects = read_settings(object_file);
    const auto solo = read_solo_spawn(game, config);
    check(std::ranges::count(objects, std::string_view("Player_Start_Location"), &Setting::name) == 1 &&
              solo.position.x == center && solo.position.z == DownhillDesign::grid &&
              solo.direction == glm::vec3(0, 0, 1),
          "A trick course must have one centered, downhill-facing rider start");

    const auto gates = read_course_gates(object_file, terrain);
    check(gates.size() == 2 && gates[0].stage == std::size_t(RaceGate::start) &&
              gates[1].stage == std::size_t(RaceGate::finish) &&
              gates[0].center.z == DownhillDesign::start && gates[1].center.z == design.finish(),
          "Trick timing needs only a start before takeoff and a finish beyond the runout");
    RaceTiming timer({0, 0, 0, 0, -1}, 0);
    for (const auto& gate : gates) {
        const auto rider = [&](float z) {
            return glm::dvec3(center, ride_surface_height(terrain, center, z) - tuning.height, z);
        };
        check(crosses_race_gate(gate, rider(gate.center.z - 1), rider(gate.center.z + 1)),
              "A centerline descent missed a trick course gate");
        const auto stage = static_cast<RaceGate>(gate.stage);
        timer.step({&stage, 1});
    }
    check(timer.phase() == RacePhase::finished && timer.results().front() > 0,
          "Trick timing did not finish without downhill checkpoints");

    std::array<bool, 2> fences{}, trees{};
    for (const auto& object : objects) {
        if (object.name == "Fence" && number(object.children, "safety_spline", 0) == 0) {
            const auto points = vector3_array(object.children, "control_points");
            check(points.size() >= 2 && points.front().z < solo.position.z && points.back().z > design.finish(),
                  "A trick course fence must cover the approach and runout");
            const bool right = points.front().x > center;
            for (const auto& point : points)
                check((right ? point.x - center : center - point.x) >= 40,
                      "A trick course fence cuts across the riding area");
            fences[right] = true;
        }
        if (object.name == "Tree_Fir_1") {
            const auto point = vector3(object.children, "loc");
            check(std::abs(point.x - center) > 48, "A trick course landmark obstructs the run");
            trees[point.x > center] = true;
        }
    }
    check(fences[0] && fences[1] && trees[0] && trees[1], "A trick course flank has no fence or trees");

    auto ride = start_downhill(terrain, start_body(terrain, solo, tuning));
    RideRecovery recovery(solo);
    const float z = design.finish() + 64;
    recovery.observe(read_recovery_paths(game, config), {center + 40, design.height(z), z});
    recovery.queue(RecoveryCause::manual);
    check(recovery.apply(ride, terrain, tuning, false) && std::abs(ride.body.position.x - center) < .005f &&
              std::abs(ride.body.position.z - z) < 3 && ride.velocity.linear.z > 2,
          "Trick course recovery returned to the grid or outside the centerline");

    const auto markers = std::ranges::count(objects, std::string_view("Fixplane_Point"), &Setting::name);
    if (mode == CourseMode::BigAir) {
        check(markers == 0, "Big Air must not install pipe wall markers");
    } else {
        check(markers == 4, "A Halfpipe needs exactly two complete wall pairs");
        HalfpipeRide pipe(game, directory, terrain, tuning.mass);
        constexpr float width = DownhillDesign::pipe_half_width;
        constexpr float begin = DownhillDesign::start + DownhillDesign::pipe_lead_in;
        const float end = design.finish() - DownhillDesign::pipe_runout;
        for (const float wall_z : {begin, end}) {
            const auto left = pipe.takeoff({center - width, 0, wall_z});
            const auto right = pipe.takeoff({center + width, 0, wall_z});
            check(left.side == 1 && left.normal.x > .99f && right.side == 2 && right.normal.x < -.99f,
                  "Halfpipe marker order must produce one inward normal at each usable lip");
        }
        check(pipe.takeoff({center, 0, (begin + end) * .5f}).side == 0 &&
                  pipe.takeoff({center - width, 0, float(DownhillDesign::grid)}).side == 0 &&
                  pipe.takeoff({center + width, 0, float(design.finish())}).side == 0,
              "Wall assistance must not treat the center, approach or runout as a lip");
    }
}
} // namespace

int main() {
    try {
        test_scene({384, 25});
        test_scene({640, 35});
        test_scene({1024, 45});
        test_trick_scene(CourseMode::BigAir, "data/levels/first_jump/ramp/");
        test_trick_scene(CourseMode::Halfpipe, "data/levels/first_pipe/halfpipe/");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
