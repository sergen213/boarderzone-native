#include "new_downhill.hpp"
#include "path_report.hpp"
#include "race_timing.hpp"
#include "ride_recovery.hpp"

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
} // namespace

int main() {
    try {
        test_scene({384, 25});
        test_scene({640, 35});
        test_scene({1024, 45});
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
