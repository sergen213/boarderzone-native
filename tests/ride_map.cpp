#include "ride_map.hpp"
#include "arcade.hpp"
#include "race_field.hpp"
#include "trajectory.hpp"
#include "workspace.hpp"
#include <cmath>
#include <fstream>
#include <stdexcept>

namespace {
using boarder::RideMap;

void check(bool ok, const char* message) {
    if (!ok) throw std::logic_error(message);
}

bool near(glm::vec2 actual, glm::vec2 expected) {
    return std::abs(actual.x - expected.x) < .0001f && std::abs(actual.y - expected.y) < .0001f;
}

void projection() {
    const auto map = RideMap::Layout::make({64, 128}, 2.5f, {.875f, .75f}, .75f, .0625f);
    const auto start = map.marker({0, {0, 45, 0}, {0, -20, 0}});
    check(near(start.center, {-256, -96}), "Map origin isn't the lower left");
    check(near(start.across, {-32, 0}) && near(start.down, {0, 32}), "Vertical fall should face +Z");
    const auto edge = map.marker({7, {157.5f, -60, 317.5f}, {3, 99, 4}});
    check(near(edge.center, {-67, -477}), "Last sample should be one cell inside map bounds");
    check(near(edge.across, {-25.6f, -19.2f}) && near(edge.down, {-19.2f, 25.6f}),
          "Wrong board UV orientation or vertical speed affected heading");
    const auto wide = RideMap::Layout::make({256, 64}, .5f, {.875f, .75f}, .75f, .0625f);
    const auto outside = wide.marker({2, {-1, 0, 33}, {-1, 0, 0}});
    check(near(outside.center, {-451, -195}), "Wide map projection clamped to texture");
    check(near(outside.across, {0, 32}) && near(outside.down, {32, 0}), "Negative X heading reversed");
}

void threshold() {
    const auto map = RideMap::Layout::make({64, 64}, 1, {.95f, .95f}, .75f, .0625f);
    const auto slow = map.marker({0, {}, {0x1p-12f, 0, -0x1p-12f}});
    check(near(slow.down, {0, 32}), "Exactly epsilon squared speed must fall back to +Z");
    const auto moving = map.marker({0, {}, {0x1p-12f, 0, -0x1.000002p-12f}});
    check(near(moving.down, {-22.627416f, -22.62742f}), "First moving diagonal was lost");
}

void ghost_markers() {
    const auto map = RideMap::Layout::make({128, 128}, 1, {.75f, .75f}, .5f, .0625f);
    const boarder::TrackPoint path[] = {{10, 20, 30}, {20, 50, 30}, {20, 40, 20}, {15, 10, 20}};
    const auto end = RideMap::Rider::ghost_end(path);
    const auto before = map.marker(RideMap::Rider::ghost(3, path, 1, end));
    check(near(before.center, {-344, -156}) && near(before.down, {-32, 0}),
          "Odd tick should reach the next point without changing segment heading");
    for (unsigned sample : {3u, 4u, 10000u}) {
        const auto ghost = RideMap::Rider::ghost(3, path, sample, end);
        const auto marker = map.marker(ghost);
        check(ghost.slot == 3 && near(marker.center, {-354, -136}) && near(marker.down, {32, 0}),
              "Ghost lost its slot, endpoint or heading at the end of the recording");
    }

    // A single-sample DAT has no segment. Even coincident markers retain
    // their own headings and share the projected position without offsets.
    const boarder::TrackPoint still[] = {{20, 0, 20}};
    const auto single = map.marker(RideMap::Rider::ghost(7, still, 10, RideMap::Rider::ghost_end(still)));
    const auto moving = map.marker(RideMap::Rider::ghost(3, path, 2, end));
    check(near(single.center, moving.center) && near(single.down, {0, 32}),
          "Stationary ghost displaced or inherited another marker's heading");

    const boarder::TrackPoint early[] = {{0, .001f, 0}, {0, 0, 0}, {0, -0.f, 0}, {20, 40, 20}, {15, 10, 20}};
    const auto stop = RideMap::Rider::ghost_end(early);
    check(RideMap::Rider::ghost(3, early, 1, stop).position == glm::vec3(0),
          "Nonzero height or a zero destination ended the ghost before its next segment");
    for (unsigned sample : {2u, 3u, 10000u}) {
        // Roll back to tick 1 but select segment 3: t = -2, not zero.
        const auto ghost = RideMap::Rider::ghost(3, early, sample, stop);
        check(ghost.position == glm::vec3(30, 100, 20) && near(map.marker(ghost).down, moving.down),
              "Early end discarded the rolled-back clock or the final segment heading");
    }
    const boarder::TrackPoint odd[] = {{1, 1, 1}, {0, 0, 0}, {9, 1, 2}, {20, 40, 20}, {15, 10, 20}};
    const auto held = RideMap::Rider::ghost(3, odd, 10, RideMap::Rider::ghost_end(odd));
    check(held.position == glm::vec3(20, 40, 20) && near(map.marker(held).down, moving.down),
          "A zero at an odd index ended playback or an even last index was consumed");
}

void live_markers(const char* directory) {
    using namespace boarder;
    Workspace overlay(std::filesystem::temp_directory_path() / "map-grid");
    const auto folder = overlay.root / "data/levels/village/tracks/easy";
    std::filesystem::create_directories(folder);
    // Angled starts give each rider lateral launch velocity. The small
    // X separation forces a sideways impulse as soon as contacts open.
    std::ofstream(folder / "object_data.txt") <<
        "Player_Start_Location { loc={731.125,0,225}; quat={1,{0,0.5,0}}; };"
        "Player_Start_Location { loc={731,0,225}; quat={1,{0,0.5,0}}; };"
        "Start_Point { loc={731,0,230}; }; Finish_Point { loc={731,0,250}; };";
    const Installation game(directory, {overlay.root});
    auto race = arcade_race(game, "data/levels/village/tracks/easy/resource_config.txt",
                            "data/characters/akiko/plrcnf.txt", "data/boards/board_1/boardcnf.txt", 17);
    race.opponents.resize(1);
    LiveRide human(game, race.course, career_character(race.human), career_board(race.human), "night");
    RaceField field(game, race, human);
    const auto& rival = field.rider(1);
    const auto map = RideMap::Layout::make({1024, 1024}, 1, {.875f, .75f}, .75f, .0625f);
    const auto heading = [&](unsigned lane) {
        return map.marker(RideMap::Rider::live(lane, field.rider(lane))).down;
    };
    const float launch = rival.frame().velocity.x;
    check(launch > 0 && near(heading(0), {0, 32}) && near(heading(1), {0, 32}),
          "Countdown markers followed unpublished launch velocities");
    for (int tick = 0; tick < 500 && !rival.frame().released; ++tick) field.step({}, false);
    check(rival.frame().released && rival.frame().velocity.x != launch &&
          near(heading(0), {0, 32}) && near(heading(1), {0, 32}),
          "The release contact rotated a marker before movement published its velocity");
    field.step({}, false);
    check(heading(0).x < 0 && heading(1).x < 0, "Moving markers did not turn with the riders");
}

void fit() {
    const auto map = RideMap::Layout::make({128, 128}, 1, {.95f, .95f}, .75f, .05f);
    check(map.fit(1920, 768, 1, 144) == 1, "Wide screen changed map proportions");
    const auto corner = map.marker({0, {0, 0, 128}, {1, 0, 1}});
    const float top = corner.center.y + .5f * (corner.across.y - corner.down.y);
    const float left = corner.center.x + .5f * (corner.across.x + corner.down.x);
    check(std::abs(768 + top * map.fit(1024, 768, 1, 400) - 400) < .0001f,
          "Rotated marker overlaps clock");
    check(std::abs(640 + left * map.fit(640, 960, 1, 144) - 320) < .0001f,
          "Portrait map intrudes into left HUD");
    check(map.fit(640, 480, 2, 260) == 0, "Exhausted vertical space inverted map");
}
} // namespace

int main(int argc, char** argv) {
    projection();
    threshold();
    ghost_markers();
    fit();
    for (int i = 1; i < argc; ++i) live_markers(argv[i]);
}
