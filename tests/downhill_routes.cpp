#include "arcade.hpp"
#include "installation.hpp"
#include "new_downhill.hpp"
#include "rival_pilot.hpp"
#include "rival_routes.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <span>
#include <stdexcept>

namespace {
using namespace boarder;
constexpr auto directory = "data/levels/route_fixture/tracks/easy/";
const auto course = std::string(directory) + "resource_config.txt";

void expect(bool condition, const char* message) {
    if (!condition) throw std::logic_error(message);
}

struct Fixture {
    fs::path root;
    Fixture() {
        auto pattern = (fs::temp_directory_path() / "boarder-downhill-routes-XXXXXX").string();
        if (!mkdtemp(pattern.data())) throw std::runtime_error("Cannot create downhill route fixture");
        root = pattern;
    }
    ~Fixture() {
        std::error_code ignored;
        fs::remove_all(root, ignored);
    }
    void write(const fs::path& relative, std::string_view bytes) const {
        const auto file = root / relative;
        fs::create_directories(file.parent_path());
        std::ofstream stream(file, std::ios::binary);
        stream.exceptions(std::ios::badbit | std::ios::failbit);
        stream << bytes;
    }
};

void drive_route(const Installation& game, const HeightField& hill, const DownhillDesign& design, unsigned lane) {
    RivalPath path(game, course, lane);
    const float x = 263.f - 2.f * lane;
    const auto& points = path.track.points;
    expect(points.front().z == design.grid && points.front().z < design.start,
           "Route does not start at the grid on the approach side of the start plane");
    float previous_z = 0;
    for (const auto& point : points) {
        expect(point.x == x && point.z > previous_z && point.z < hill.rows * hill.spacing,
               "Route leaves its lane, reverses, or exits the grid");
        previous_z = point.z;
    }
    expect(points.back().z >= design.finish() + 48, "Route runs out of waypoints past the finish");

    RivalPilot pilot(game, path);
    RivalFrame rider{{x, 0, 0}, {0, 0, 20}, {1, 0, 0}, 20, 1, false, false, {0, 0, 1}};
    const RecoveryView observer{};
    std::uint32_t seed = 1;
    for (int z = design.grid; z <= design.finish(); z += design.spacing) {
        rider.position.z = static_cast<float>(z);
        rider.position.y = design.height(rider.position.z);
        const auto control = pilot.drive(hill, rider, {}, observer, seed, 0);
        expect(std::abs(control.keys.steering) < .01f && control.keys.push && !control.keys.jump &&
                   !control.brake && !control.teleport,
               "Generated route cannot be ridden straight through its finish without braking or recovery");
    }
    rider.position.x += .5f;
    expect(pilot.drive(hill, rider, {}, observer, seed, 0).keys.steering < -.01f,
           "Pilot stopped steering by the finish instead of following the runout");
}

void check_design(const DownhillDesign& design) {
    const Fixture files;
    files.write("data/characters/plrgencnf.txt", "jump_init_magnitude_factor = 0.4;\n");
    DownhillFiles generated;
    add_downhill_routes(generated, design);
    for (const auto& [leaf, contents] : generated) {
        expect(!leaf.starts_with("replays/"), "New course depends on a replay");
        files.write(fs::path(directory) / leaf, contents);
    }
    const Installation game(files.root);
    const auto ratings = course_rival_ratings(game, course);
    // Default rider Akiko is first in the menu. CPU slots keep ratings
    // 1 through 4, then wrap to 0 even though the human did not use it.
    const std::array arcade_ratings{ratings[1], ratings[2], ratings[3], ratings[4], ratings[0]};
    for (std::uint32_t start_seed = 0; start_seed < 28; ++start_seed) {
        auto seed = start_seed;
        const auto routes = rival_routes(game, course, arcade_ratings, seed);
        expect(routes.size() == arcade_ratings.size(), "Arcade did not load five rivals for the new course");
        for (std::size_t cpu = 0; cpu < routes.size(); ++cpu)
            expect(routes[cpu].number == cpu + 2, "Default Arcade rival drew a route outside its own grid lane");
    }

    HeightField hill{design.columns, static_cast<std::uint32_t>(design.rows()), static_cast<float>(design.spacing),
                     std::vector<float>(design.columns * design.rows())};
    for (std::size_t row = 0; row < hill.rows; ++row)
        std::ranges::fill(std::span(hill.heights).subspan(row * hill.columns, hill.columns),
                         design.height(static_cast<float>(row) * hill.spacing));
    for (unsigned lane = 0; lane < 8; ++lane)
        drive_route(game, hill, design, lane);
}
} // namespace

int main() try {
    check_design({.length = 384, .grade = 25});
    check_design({.length = 1024, .grade = 45});
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
