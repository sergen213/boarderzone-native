#include "ride_replay.hpp"
#include "live_ride.hpp"
#include "trajectory.hpp"
#include <fstream>
#include <iostream>
#include <limits>
#include <nlohmann/json.hpp>
#include <random>
#include <stdexcept>

namespace {
using namespace boarder;
namespace fs = std::filesystem;

struct Fixture {
    fs::path folder = fs::temp_directory_path() / ("boarderzone-replay-" + std::to_string(std::random_device{}()));
    Fixture() { if (!fs::create_directory(folder)) throw std::runtime_error("Cannot create replay fixture"); }
    ~Fixture() { std::error_code ec; fs::remove_all(folder, ec); }
};

void require(bool ok, const char* message) {
    if (!ok) throw std::logic_error(message);
}

void rejects(auto action, const char* message) {
    try { action(); }
    catch (const std::runtime_error&) { return; }
    throw std::logic_error(message);
}

constexpr ReplayAnimation pose{
    {{{5, .125f}, {14, .25f}, .375f}, {{35, .5f}, {43, 1}, .625f}, .75f},
    -.125f, .0625f, true};

void round_trip(const fs::path& folder) {
    RideReplay replay;
    LiveFrame frame;
    frame.tick = 1;
    frame.position = {8, -20, 3};
    frame.display_y = -20.035f;
    frame.airborne = false;
    replay.append(frame, pose, 0);
    ++frame.tick;
    replay.append(frame, pose, 0);
    ++frame.tick;
    frame.position = {12, -16, 5};
    frame.rotation = {{0, 0, -1}, {0, 1, 0}, {1, 0, 0}};
    frame.display_y = -16.25f;
    frame.airborne = true;
    replay.append(frame, pose, -.375f);
    ++frame.tick;
    frame.position.z = 7;
    frame.airborne = false;
    auto landed = pose;
    landed.flip_output_z = false;
    replay.append(frame, landed, .125f);

    const auto file = folder / "run.dat";
    constexpr std::array markers{1u, 2u, 3u};
    replay.save(file, "Test", markers);
    rejects([&] { replay.save(file, "Other", markers); }, "Overwrote a saved run");
    std::vector<ReplayAnimation> animations;
    const auto route = read_replay_motion(file, true, &animations);
    require(route.rider == "Test" && route.markers == std::vector<std::uint32_t>{1, 2, 3},
            "Lost the rider or zero-based gate times");
    require(route.points.size() == 4 && route.points[0].x == 8 && route.points[1].x == 8 &&
            route.points[0].y == -20.035f && route.points[1].y == -20.035f &&
            route.points[2].x == 12 && route.points[2].y == -16.25f && route.points[2].z == 5 &&
            route.points[3].z == 7, "Dropped countdown samples or used the uncorrected physics position");
    require(route.orientations.at(2) == frame.rotation, "Transposed the rider basis");
    require(read_replay_motion(file).no_contact == std::vector<std::uint8_t>{0, 0, 1, 0},
            "Airborne flag missing or inverted");
    const auto& saved = animations.at(2);
    const auto& a = saved.pose.first;
    const auto& b = saved.pose.second;
    require(a.first.index == 5 && a.second.index == 14 && a.first.phase == .125f && a.second.phase == .25f &&
            a.second_weight == .375f && b.first.index == 35 && b.second.index == 43 && b.first.phase == .5f &&
            b.second.phase == 1 && b.second_weight == .625f && saved.pose.second_weight == .75f,
            "Incorrect clip order, phases or nested blend weights");
    require(saved.left_leg_adjustment == -.125f && saved.right_leg_adjustment == .0625f &&
            saved.flip_output_z && !animations.at(3).flip_output_z, "Incorrect leg corrections or stance");

    // The native loader checks the cant float but does not retain it. Inspect
    // this unaligned field and the unused slot independently of that loader.
    std::ifstream input(file, std::ios::binary);
    constexpr int start = 24 + 5 + 3 * 4;
    input.seekg(start + 2 * 109 + 104);
    float cant = 0;
    input.read(reinterpret_cast<char*>(&cant), 4);
    require(input && cant == -.375f, "Replay did not store the signed cant angle at byte 104");
    std::array<char, 109> tail;
    input.seekg(start + 4 * 109);
    input.read(tail.data(), tail.size());
    require(input && tail == std::array<char, 109>{}, "Surplus slot contains stale sample data");

    replay.clear();
    frame.tick = 1;
    replay.append(frame, landed, 0);
    const auto retry = folder / "retry.dat";
    replay.save(retry, "R", std::array{0u});
    const auto result = read_replay_motion(retry);
    require(result.points.size() == 1 && result.points.front().z == 7 && result.markers == std::vector{0u},
            "Restart retained samples or markers from the previous run");

    // Valid container and finite values don't guarantee safe camera coordinates.
    std::fstream broken(retry, std::ios::in | std::ios::out | std::ios::binary);
    broken.seekp(24 + 2 + 4 + 44);
    const float extreme = std::numeric_limits<float>::max();
    broken.write(reinterpret_cast<const char*>(&extreme), sizeof(extreme));
    broken.close();
    rejects([&] { read_replay_motion(retry); }, "Accepted unusable world coordinate in local replay");
    rejects([&] { inspect_trajectory(retry, true); }, "Replay verification approved an unplayable recording");
}

void invalid(const fs::path& file) {
    RideReplay replay;
    LiveFrame frame;
    frame.tick = 1;
    auto invalid_pose = pose;
    invalid_pose.pose.second_weight = 0;
    invalid_pose.pose.second.second.index = 44;
    rejects([&] { replay.append(frame, invalid_pose, 0); }, "Saved an invalid inactive clip");
    const float nan = std::numeric_limits<float>::quiet_NaN();
    rejects([&] { replay.append(frame, pose, nan); }, "Saved a non-finite cant angle");
    frame.display_y = nan;
    rejects([&] { replay.append(frame, pose, 0); }, "Saved a non-finite display position");
    frame.display_y = 0;
    frame.rotation[1][1] = -1;
    rejects([&] { replay.append(frame, pose, 0); }, "Saved a reflected basis");
    frame.rotation[1][1] = 1;
    replay.append(frame, pose, 0);
    rejects([&] { replay.append(frame, pose, 0); }, "Duplicated a tick");
    frame.tick = 3;
    rejects([&] { replay.append(frame, pose, 0); }, "Skipped a tick");
    frame.tick = 2;
    replay.append(frame, pose, 0);
    rejects([&] { replay.save(file, std::string_view("A\0B", 3), std::array{1u}); }, "Saved an embedded NUL");
    rejects([&] { replay.save(file, "A", std::array{1u, 0u}); }, "Saved unordered markers");
    rejects([&] { replay.save(file, "A", std::array{2u}); }, "Allowed a marker in the surplus slot");
    require(!fs::exists(file), "Rejected recording left an output file");
}
} // namespace

int main() try {
    const Fixture fixture;
    round_trip(fixture.folder);
    invalid(fixture.folder / "invalid.dat");
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
