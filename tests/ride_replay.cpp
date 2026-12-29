#include "ride_replay.hpp"
#include "live_ride.hpp"
#include "replay_transform.hpp"
#include "review_recording.hpp"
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

void rejects(auto action, const char* message, std::string_view diagnostic = {}) {
    try { action(); }
    catch (const std::runtime_error& error) {
        require(std::string_view(error.what()).contains(diagnostic), message);
        return;
    }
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
    replay.append(frame.tick, frame, pose, 0);
    ++frame.tick;
    replay.append(frame.tick, frame, pose, 0);
    ++frame.tick;
    frame.position = {12, -16, 5};
    frame.rotation = {{0, 0, -1}, {0, 1, 0}, {1, 0, 0}};
    frame.display_y = -16.25f;
    frame.airborne = true;
    replay.append(frame.tick, frame, pose, -.375f);
    ++frame.tick;
    frame.position.z = 7;
    frame.airborne = false;
    auto landed = pose;
    landed.flip_output_z = false;
    replay.append(frame.tick, frame, landed, .125f);

    const auto file = folder / "run.dat";
    constexpr std::array markers{1u, 2u, 3u};
    replay.save(file, "Test", markers, replay.size());
    rejects([&] { replay.save(file, "Other", markers, replay.size()); }, "Overwrote a saved run");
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

    require(replay_cant_at(route.cant_angles, 2.25) == -.25f && replay_cant_at(route.cant_angles, 3) == .125f,
            "Playback lost the signed cant or interpolated into the spare slot");
    const auto controls = inspect_replay_pose(file, 2);
    require(controls.at("cant_angle") == -.375f && controls.at("no_contact") == true,
            "Pose inspection reported the wrong controls for the airborne sample");

    // Inspect the unaligned field and unused slot independently of the loader.
    std::ifstream input(file, std::ios::binary);
    constexpr int start = 24 + 5 + 3 * 4;
    input.seekg(start + 2 * 109 + 104);
    float cant = 0;
    input.read(reinterpret_cast<char*>(&cant), 4);
    require(input && cant == -.375f, "Replay did not store the signed cant angle at byte 104");
    std::array<char, 109> tail;
    input.seekg(start + 4 * 109);
    input.read(tail.data(), tail.size());
    std::array<char, 109> unused{};
    for (const auto offset : {56, 72, 88}) {
        unused[offset + 2] = static_cast<char>(0x80);
        unused[offset + 3] = 0x3f;
    }
    require(input && tail == unused, "Spare slot lost its identity basis or leaked stale sample data");
    input.close();

    // Playback must end on the recorded landing even without the writer's extra slot.
    constexpr auto sample_end = start + 4 * 109;
    fs::resize_file(file, sample_end);
    const auto compact = read_replay_motion(file, true, &animations);
    require(compact.markers == route.markers && compact.points.size() == 4 && compact.points.back().z == 7 &&
            compact.no_contact.back() == 0 && !animations.at(3).flip_output_z,
            "Lost the finish marker or landing when the unused slot was absent");
    fs::resize_file(file, sample_end - 1);
    rejects([&] { read_replay_motion(file); }, "Accepted a truncated final landing sample");

    replay.clear();
    frame.tick = 1;
    replay.append(frame.tick, frame, landed, 0);
    const auto retry = folder / "retry.dat";
    replay.save(retry, "R", std::array{0u}, replay.size());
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

void recording_growth(const fs::path& folder) {
    RideReplay replay;
    LiveFrame frame;
    for (frame.tick = 1; frame.tick <= 6000; ++frame.tick) {
        frame.position.x = static_cast<float>(frame.tick);
        replay.append(frame.tick, frame, pose, .125f);
    }
    auto next = pose;
    next.pose.first.first.phase = std::numeric_limits<float>::quiet_NaN();
    rejects([&] { replay.append(frame.tick, frame, next, .25f); }, "Committed a corrupt pose at the growth boundary");
    next.pose.first.first.phase = .875f;
    frame.position.x = 6001;
    frame.airborne = true;
    replay.append(frame.tick, frame, next, .25f);
    const auto file = folder / "extended.dat";
    replay.save(file, "Long", std::array{0u, 5999u, 6000u}, replay.size());
    std::vector<ReplayAnimation> animations;
    const auto route = read_replay_motion(file, true, &animations);
    require(route.points.size() == 6001 && route.points.front().x == 1 &&
            route.points.at(5999).x == 6000 && route.points.back().x == 6001 &&
            route.cant_angles.at(5999) == .125f && route.cant_angles.back() == .25f &&
            animations.at(5999).pose.first.first.phase == .125f &&
            animations.at(6000).pose.first.first.phase == .875f && route.no_contact.back(),
            "Growing a recording corrupted a sample or played the spare slot");
}

void review_overflow() {
    ReviewRecording review(1, 2);
    auto sample = pose;
    const glm::mat3 basis(1.f);
    review.append({8, -20, 3}, basis, sample, 0.f, false);
    review.mark_start();
    review.mark_finish();
    sample.left_leg_adjustment = .0625f;
    review.append({8, -19, 4}, basis, sample, -.25f, true);
    require(!review.overflowed() && review.path.points.size() == 2 && review.path.points.back().y == -19 &&
            review.path.markers == std::vector<std::uint32_t>{1, 1} &&
            review.path.cant_angles.back() == -.25f && review.path.no_contact.back() &&
            review.poses.back().left_leg_adjustment == .0625f,
            "The last valid review sample or its markers were lost");
    review.append({8, -19, 5}, basis, sample, 0.f, false);
    review.mark(1);
    review.mark_finish();
    review.append({8, -19, 6}, basis, sample, 0.f, false);
    require(review.overflowed() && review.path.points.empty() && review.path.markers.empty() &&
            review.path.orientations.empty() && review.path.cant_angles.empty() &&
            review.path.no_contact.empty() && review.poses.empty(), "An overlong review left a playable prefix");

    ReviewRecording unstarted(0, 2);
    unstarted.discard_overflow();
    unstarted.mark_start();
    require(unstarted.path.markers.empty(), "An abandoned lane recovered a start marker without samples");

    review.restart(1);
    review.append({9, -20, 6}, basis, pose, 0.f, false);
    review.mark_start();
    review.append({9, -20, 7}, basis, pose, 0.f, false);
    require(!review.overflowed() && review.path.points.size() == 2 &&
            review.path.markers == std::vector<std::uint32_t>{1, 0} &&
            review.path.points.front().z == 6 && review.path.points.back().z == 7,
            "A retry inherited the discarded recording");
}

void unnamed_rider(const fs::path& file) {
    RideReplay replay;
    LiveFrame frame;
    frame.tick = 1;
    frame.position = {8, -20, 3};
    frame.display_y = -20.035f;
    frame.airborne = true;
    replay.append(frame.tick, frame, pose, -.375f);
    ++frame.tick;
    frame.position.x = 12;
    frame.airborne = false;
    auto landed = pose;
    landed.flip_output_z = false;
    replay.append(frame.tick, frame, landed, .125f);
    replay.save(file, {}, std::array{0u, 1u}, replay.size());

    // Both editions write a single NUL before the unaligned marker words.
    std::ifstream input(file, std::ios::binary);
    std::array<std::uint32_t, 6> header{};
    input.read(reinterpret_cast<char*>(header.data()), sizeof(header));
    require(header == std::array{5u, 2u, 1u, 1u, 2u, 4u} && input.get() == 0,
            "An unnamed rider still needs a one-byte name field");
    std::vector<ReplayAnimation> animation;
    const auto route = read_replay_motion(file, false, &animation);
    require(route.rider.empty() && route.markers == std::vector{0u, 1u} &&
            route.points.at(0).x == 8 && route.points.at(1).x == 12 &&
            animation.at(0).flip_output_z && !animation.at(1).flip_output_z &&
            route.no_contact == std::vector<std::uint8_t>{1, 0},
            "Empty rider name shifted the markers or adjacent poses");
}

void replay_headers(const fs::path& file) {
    RideReplay replay;
    LiveFrame frame;
    frame.tick = 1;
    frame.position.x = 7;
    replay.append(frame.tick, frame, pose, -.375f);
    replay.save(file, "Rider", std::array{0u}, replay.size());

    auto replace_header = [&](std::uint32_t version, std::uint32_t count, std::uint32_t width) {
        std::fstream output(file, std::ios::in | std::ios::out | std::ios::binary);
        const std::array header{version, 1u, count, width, 1u, 4u};
        output.write(reinterpret_cast<const char*>(header.data()), sizeof(header));
        output.write("A\0B\0\0\0", 6);
        require(bool(output), "Could not change replay header");
    };
    replace_header(5, 3, 2);
    const auto wide = read_replay_motion(file, true);
    require(wide.rider.empty() && wide.markers == std::vector{0u} &&
            wide.points.at(0).x == 7 && wide.cant_angles.at(0) == -.375f,
            "Non-byte rider name was decoded or shifted the marker and sample fields");
    replace_header(5, 6, 1);
    rejects([&] { read_replay_motion(file); }, "Accepted an embedded NUL in a byte name");
    replace_header(5, 3, 0);
    rejects([&] { read_replay_motion(file); }, "Accepted a zero rider element width");
    replace_header(5, 0x80000003u, 2);
    rejects([&] { read_replay_motion(file); }, "Wrapped the rider field size");
    replace_header(6, 3, 2);
    rejects([&] { read_replay_motion(file); }, "Played samples from an unknown future version");
    for (const auto version : {0u, 1u, 2u, 3u, 4u}) {
        replace_header(version, 3, 2);
        fs::resize_file(file, 8);
        rejects([&] { read_replay_motion(file); }, "Did not diagnose a retired replay format",
                "no longer supported");
    }
}

void invalid(const fs::path& file) {
    RideReplay replay;
    LiveFrame frame;
    frame.tick = 1;
    auto invalid_pose = pose;
    invalid_pose.pose.second_weight = 0;
    invalid_pose.pose.second.second.index = 44;
    rejects([&] { replay.append(frame.tick, frame, invalid_pose, 0); }, "Saved an invalid inactive clip");
    const float nan = std::numeric_limits<float>::quiet_NaN();
    rejects([&] { replay.append(frame.tick, frame, pose, nan); }, "Saved a non-finite cant angle");
    frame.display_y = nan;
    rejects([&] { replay.append(frame.tick, frame, pose, 0); }, "Saved a non-finite display position");
    frame.display_y = 0;
    frame.position.x = 0x1p20f;
    rejects([&] { replay.append(frame.tick, frame, pose, 0); }, "Recorded a position that playback cannot use");
    frame.position.x = 0;
    frame.rotation[1][1] = -1;
    rejects([&] { replay.append(frame.tick, frame, pose, 0); }, "Saved a reflected basis");
    frame.rotation[1][1] = 1;
    replay.append(frame.tick, frame, pose, 0);
    rejects([&] { replay.append(frame.tick, frame, pose, 0); }, "Duplicated a tick");
    frame.tick = 3;
    rejects([&] { replay.append(frame.tick, frame, pose, 0); }, "Skipped a tick");
    frame.tick = 2;
    replay.append(frame.tick, frame, pose, 0);
    rejects([&] { replay.save(file, std::string_view("A\0B", 3), std::array{1u}, replay.size()); },
            "Saved an embedded NUL");
    rejects([&] { replay.save(file, "A", std::array{1u, 0u}, replay.size()); }, "Saved unordered markers");
    rejects([&] { replay.save(file, "A", std::array{2u}, replay.size()); }, "Allowed a marker in the surplus slot");
    require(!fs::exists(file), "Rejected recording left an output file");
    frame.tick = 3;
    replay.append(frame.tick, frame, pose, 0);
    rejects([&] { replay.save(file, "A", std::array{0u, 3u, 1u}, replay.size(), RideReplay::Kind::numbered); },
            "Saved an out-of-bounds checkpoint before the finish slot");
    replay.save(file, "A", std::array{0u, 2u, 1u}, replay.size(), RideReplay::Kind::numbered);
    require(read_replay_motion(file).markers == std::vector{0u, 2u, 1u},
            "Numbered ghost lost a later checkpoint or rewrote its finish");
}
} // namespace

int main() try {
    const Fixture fixture;
    round_trip(fixture.folder);
    recording_growth(fixture.folder);
    review_overflow();
    unnamed_rider(fixture.folder / "unnamed.dat");
    replay_headers(fixture.folder / "header.dat");
    invalid(fixture.folder / "invalid.dat");
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
