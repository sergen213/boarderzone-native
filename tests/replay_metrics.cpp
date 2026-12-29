#include "installation.hpp"
#include "replay_clock.hpp"
#include "replay_metrics.hpp"
#include "replay_readout.hpp"
#include "trajectory.hpp"

#include <algorithm>
#include <bit>
#include <cfenv>
#include <cmath>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <limits>
#include <random>
#include <stdexcept>
#include <nlohmann/json.hpp>

namespace {
namespace fs = std::filesystem;
using boarder::TrackPoint;
using nlohmann::json;
constexpr auto config = "TRACK\\resource_config.txt";
constexpr auto file = "track/replays/run.dat";

void word(std::ostream& stream, std::uint32_t value) {
    for (int shift = 0; shift < 32; shift += 8) stream.put(static_cast<char>(value >> shift));
}
void scalar(std::ostream& stream, float value) { word(stream, std::bit_cast<std::uint32_t>(value)); }

struct Fixture {
    fs::path root = fs::temp_directory_path() / ("boarderzone-motion-" + std::to_string(std::random_device{}()));
    Fixture() {
        if (!fs::create_directory(root)) throw std::runtime_error("Cannot create replay fixture");
        fs::create_directories(root / "track/replays/sub");
        fs::create_directories(root / "other/replays");
        std::ofstream(root / "track/Resource_Config.txt") <<
            "binary_map_file = \"flat.bin\"; binary_map_scale = 1; height_map_pixel_size = 32;"
            "height_map_delta_file = \"flat.bin\";";
        std::ofstream grid(root / "flat.bin", std::ios::binary);
        word(grid, 2);
        word(grid, 2);
        for (int i = 0; i < 4; ++i) scalar(grid, 0);
        std::ofstream(root / "track/Object_Data.txt") <<
            "Start_Point { loc = {1,0,1.0625}; }; Check_Point_1 { loc = {1,0,0.625}; };"
            "Check_Point_1 { loc = {1,0,4}; }; Check_Point_2 { loc = {1,0,5}; };"
            "Finish_Point { loc = {1,0,7}; };";
        std::ofstream ai(root / "track/replays/ai.dat", std::ios::binary);
        for (auto field : {1, 0, 0, 0, 1, 1, 1, 0}) word(ai, field);
    }
    ~Fixture() {
        std::error_code error;
        fs::remove_all(root, error);
    }

    void save(const std::vector<TrackPoint>& points, unsigned clip = 1, float axis = 1,
              const char* path = file, bool boundary_marker = true) const {
        save_marked(points, boundary_marker ? std::initializer_list<std::uint32_t>{std::uint32_t(points.size())}
                                           : std::initializer_list<std::uint32_t>{}, clip, axis, path);
    }

    void save_marked(const std::vector<TrackPoint>& points, std::initializer_list<std::uint32_t> markers,
                     unsigned clip = 1, float axis = 1, const char* path = file) const {
        std::ofstream stream(root / path, std::ios::binary);
        word(stream, 5);
        word(stream, points.size());
        for (auto field : {2, 1, int(markers.size()), 4}) word(stream, field);
        stream.write("a", 2);
        for (const auto marker : markers) word(stream, marker);
        for (const auto& p : points) {
            word(stream, clip);
            for (int i = 0; i < 10; ++i) word(stream, 0);
            scalar(stream, p.x);
            scalar(stream, p.y);
            scalar(stream, p.z);
            for (int i = 0; i < 9; ++i) scalar(stream, i % 4 ? 0.f : axis);
            for (int i = 0; i < 17; ++i) stream.put(0);
        }
        for (int i = 0; i < 109; ++i) stream.put('\xff'); // never parsed as a pose
    }
};

void close_to(double actual, double expected) {
    if (std::abs(actual - expected) > 1e-4)
        throw std::runtime_error("Expected " + std::to_string(expected) + ", got " + std::to_string(actual));
}

void playback_pairs(const Fixture& fixture) {
    using boarder::named_pair;
    using boarder::replay_pair;
    const auto require_pair = [](boarder::ReplayPair actual, std::size_t current, std::size_t next, float fraction) {
        if (actual.current != current || actual.next != next || actual.fraction != fraction)
            throw std::runtime_error("Incorrect DAT playback endpoints or fraction");
    };

    require_pair(replay_pair(6, 0), 0, 1, 0);
    require_pair(replay_pair(6, 1), 0, 1, 1);
    require_pair(replay_pair(6, 2), 2, 3, 0);
    require_pair(replay_pair(6, 2.5), 2, 3, .5f);
    require_pair(replay_pair(6, 3), 2, 3, 1);
    require_pair(replay_pair(6, -3), 0, 1, 0);
    require_pair(replay_pair(6, 50), 4, 5, 1);
    require_pair(replay_pair(5, 50), 4, 4, 0);
    require_pair(replay_pair(1, 0), 0, 0, 0);
    require_pair(named_pair(6, 1), 1, 1, 0);
    require_pair(named_pair(6, 2.5), 2, 3, .5f);
    require_pair(named_pair(6, 50), 5, 5, 0);

    constexpr TrackPoint samples[] = {{1, 1, 1}, {0, 0, 0}, {3, 1, 1}, {7, 1, 1}, {9, 1, 1}, {10, 1, 1}};
    const boarder::LiveGhostClock live(samples);
    require_pair(live.pair_at(0), 0, 1, 0);
    require_pair(live.pair_at(1), 0, 1, 1);
    require_pair(live.pair_at(2), 2, 3, 0);
    require_pair(live.pair_at(6), 4, 5, 1);
    if (live.sample_at(1) != 1 || live.sample_at(5) != 5 || live.sample_at(6))
        throw std::runtime_error("A live ghost reported a hold as a named sample or started one tick late");

    const boarder::LiveGhostClock even_tail{std::span(samples).first<5>()};
    require_pair(even_tail.pair_at(3), 2, 3, 1);
    require_pair(even_tail.pair_at(4), 3, 4, 0);
    require_pair(named_pair(5, 4), 4, 4, 0);

    constexpr TrackPoint zero_start[] = {{0, 0, 0}, {1, 2, 3}, {4, 5, 6}, {7, 8, 9}};
    const boarder::LiveGhostClock zero(zero_start);
    require_pair(zero.pair_at(1), 2, 3, -2);
    const boarder::LiveGhostClock singleton{std::span(samples).first<1>()};
    require_pair(singleton.pair_at(1), 0, 0, 0);

    const double after_one = std::nextafter(1.f, 2.f);
    require_pair(replay_pair(6, after_one), 1, 2, std::numeric_limits<float>::epsilon());
    require_pair(named_pair(6, after_one), 1, 1, 0);

    const int mode = std::fegetround();
    if (mode == -1 || std::fesetround(FE_UPWARD) != 0)
        throw std::runtime_error("Could not set rounding mode for DAT playback test");
    const auto upward = replay_pair(6, 3);
    if (std::fesetround(mode) != 0) throw std::runtime_error("Could not restore rounding mode");
    require_pair(upward, 2, 3, 1);

    // The Alpine Easy Halfpipe Guide has a pose change at 1126/1127.
    // Give that pair and the following segment different speeds in a synthetic DAT.
    constexpr auto guide = "track/replays/Guide.dat";
    std::vector<TrackPoint> points(1129, {1, 0, 0});
    points[1127].x = 2;
    points[1128].x = 4;
    fixture.save(points, 1, 1, guide, false);
    const auto route = boarder::read_replay_motion(fixture.root / guide);
    const auto first = boarder::replay_readout(route, 1126);
    const auto second = boarder::replay_readout(route, 1127);
    const auto tail = boarder::replay_readout(route, 1128);
    require_pair(replay_pair(route.points.size(), 1126), 1126, 1127, 0);
    require_pair(replay_pair(route.points.size(), 1127), 1126, 1127, 1);
    if (first.marked_clock || second.displayed_centiseconds() != 1127 || tail.speed_kmh)
        throw std::runtime_error("Guide HUD used a race clock or read the surplus record");
    close_to(first.speed_kmh.value_or(-1), 360);
    close_to(second.speed_kmh.value_or(-1), 360);
}

void recording_cut_readout() {
    boarder::Trajectory route;
    const auto expect_speed = [&](double sample, double kmh) {
        const auto speed = boarder::replay_readout(route, sample).speed_kmh;
        if (!speed) throw std::runtime_error("Replay HUD hid speed at " + std::to_string(sample));
        close_to(*speed, kmh);
    };
    const auto expect_no_speed = [&](double sample) {
        const auto readout = boarder::replay_readout(route, sample);
        if (readout.speed_kmh) throw std::runtime_error("Replay HUD showed speed at " + std::to_string(sample));
        return readout;
    };

    route.markers = {1, 3, 4};
    route.points = {{1, 0, 0}, {1.25f, 0, 0}, {1.5f, 0, 0}, {33.5f, 0, 0}, {34, 0, 0}, {34.5f, 0, 0}};
    expect_speed(0, 90);
    expect_speed(1.75, 90);
    for (double at : {2., 2.5, 3.}) {
        const auto cut = expect_no_speed(at);
        if (!cut.marked_clock) throw std::runtime_error("Replay HUD lost the downhill clock at a cut");
        close_to(cut.elapsed_ticks, at - 1);
    }
    expect_speed(std::nextafter(3.f, 4.f), 180);
    expect_speed(5, 180); // An odd tail still selects its preceding interval.
    close_to(boarder::replay_readout(route, 5).elapsed_ticks, 3);
    route.points.push_back({35, 0, 0});
    expect_no_speed(6); // An even tail has no interval.

    route.markers.clear();
    route.points = {{1, 0, 0}, {33, 0, 0}, {33.25f, 0, 0}, {33.5f, 0, 0}, {33.75f, 0, 0}, {65.75f, 0, 0}};
    // The first and last intervals can be cuts without an outer neighbor.
    for (double at : {0., .5, 1., 4., 4.5, 5.}) {
        const auto cut = expect_no_speed(at);
        if (cut.marked_clock || cut.displayed_centiseconds() != std::size_t(at))
            throw std::runtime_error("Replay HUD changed file time at a cut");
    }
    expect_speed(1.25, 90);
    expect_speed(3.75, 90);

    // A sharp turn at sustained high speed is not a cut.
    route.points = {{1, 0, 1}, {3, 0, 1}, {3, 0, 3}, {1, 0, 3}, {1, 0, 3}, {1, 0, 3}};
    expect_speed(0, 720);
    expect_speed(1.5, 720);
    expect_speed(2.5, 720);
    expect_speed(4, 0); // A real zero remains a speed, not an omitted estimate.
}

void straight(const Fixture& fixture) {
    std::vector<TrackPoint> points(6, {1, 0, 0});
    for (int i = 1; i <= 50; ++i) points.push_back({1, 0, i / 8.f});
    for (int i = 1; i <= 20; ++i) points.push_back({1, 0, 6.25f + i / 16.f});
    points.insert(points.end(), 25, {1, 0, 7.5f});
    fixture.save(points);
    const boarder::Installation game(fixture.root);
    const auto report = boarder::verify_replay(game, config, "Track\\Replays\\RUN.DAT");
    const auto& m = report.at("movement");
    const auto& thresholds = m.at("speed_thresholds");
    if (m.at("distance_3d") != 7.5 || m.at("peak_speed") != 12.5 || m.at("seconds") != 1 ||
        m.at("motion_start_sample") != 5 || thresholds.at(1).at("first_reached").at("sample") != 6 ||
        thresholds.at(1).at("first_reached").at("seconds_from_motion") != 0.01 ||
        !thresholds.at(2).at("first_reached").is_null() || !m.at("tightest_arc_estimate").is_null() ||
        m.at("first_stop_estimate").at("distance") != 1.25)
        throw std::runtime_error("Incorrect lead-in, threshold, distance or stationary tail");
    const auto& course = report.at("course_estimate");
    const auto& hits = course.at("ordered_crossings");
    if (hits.at("start_point").at("sample") != 13.5 || hits.at("check_point_1").at("sample") != 37 ||
        hits.at("check_point_2").at("sample") != 45 || course.at("start_to_finish_seconds") != 0.535)
        throw std::runtime_error("Gate interpolation used an early alternative or a marker");
    for (const auto& check : report.at("cursor_checks")) {
        const auto& rate = check.at("schedule");
        if (rate == "irregular") {
            if (check.at("repeated_frames") == 0 || check.at("undisplayed_samples") == 0)
                throw std::runtime_error("Irregular clock omitted stalls or sub-tick frames");
        } else {
            const int fps = std::stoi(rate.get<std::string>());
            if (check.at("frames") != fps + 1 || check.at("repeated_frames") != std::max(0, fps - 100) ||
                check.at("undisplayed_samples") != std::max(0, 100 - fps))
                throw std::runtime_error("Incorrect presentation coverage for one second of playback");
        }
    }
    // A missing required split must not silently become a full course time.
    std::ofstream(fixture.root / "track/Object_Data.txt") <<
        "Start_Point { loc = {1,0,1}; }; Check_Point_1 { loc = {40,0,2}; }; Finish_Point { loc = {1,0,7}; };";
    const auto partial = boarder::verify_replay(game, config, file).at("course_estimate");
    if (!partial.at("start_to_finish_seconds").is_null() ||
        !partial.at("ordered_crossings").at("check_point_1").is_null())
        throw std::runtime_error("Out-of-width checkpoint accepted");
}

void arc_and_flight(const Fixture& fixture) {
    std::vector<TrackPoint> path;
    for (int i = 0; i <= 25; ++i) path.push_back({2, 0, 8 * i / 25.f});
    for (int i = 1; i <= 25; ++i) path.push_back({2 + 6 * i / 25.f, 0, 8});
    fixture.save(path);
    const boarder::Installation game(fixture.root);
    const auto arc = boarder::verify_replay(game, config, file).at("movement").at("tightest_arc_estimate");
    close_to(arc.at("radius_xz"), 5); // right triangle with a 10-unit hypotenuse
    close_to(arc.at("speed_loss"), 8);

    path.assign(15, {2, -2, 0}); // no observed take-off
    path.push_back({2, -0.5, 0});
    for (int i = 1; i <= 12; ++i) path.push_back({2 + i / 8.f, -1.5f, 0});
    path.push_back({2 + 13 / 8.f, -0.5f, 0});
    path.insert(path.end(), 15, {3, -3, 0});
    path.push_back({65, -3, 0}); // no terrain, cannot bridge this gap
    path.push_back({3, -0.5f, 0});
    path.insert(path.end(), 15, {3, -3, 0}); // no observed landing
    fixture.save(path);
    const auto report = boarder::verify_replay(game, config, file);
    const auto& m = report.at("movement");
    const auto& jump = m.at("longest_jump_estimate");
    if (m.at("jump_estimates") != 1 || jump.at("air_seconds") != 0.12 || jump.at("distance_xz") != 1.5 ||
        !report.at("course_estimate").at("ordered_crossings").at("finish_point").is_null())
        throw std::runtime_error("Partial jump, off-grid segment or missing finish misclassified");
    close_to(jump.at("landing_speed"), 100.77822);
}

void partial_markers(const Fixture& fixture) {
    const std::vector<TrackPoint> points{{1, 0, 1}, {2, 0, 1}, {3, 0, 1}, {4, 0, 1}, {5, 0, 1}};
    constexpr auto clip = "track/replays/short.dat";
    constexpr auto single = "track/replays/one.dat";
    fixture.save_marked(points, {2, 3, 0});
    fixture.save_marked({points[0], points[1]}, {1, 0, 0}, 1, 1, clip);
    fixture.save_marked({points[0]}, {0, 0, 0}, 1, 1, single);
    const boarder::Installation game(fixture.root);
    const auto partial = boarder::verify_replay(game, config, file);
    if (partial.at("markers") != json::array({2, 3, 0}) ||
        partial.at("marker_estimate").at("first_split_seconds") != 0.01 ||
        !partial.at("marker_estimate").at("finish_seconds").is_null())
        throw std::runtime_error("A replay with no finish lost its split or reported a finish time");

    fixture.save_marked(points, {2, 0, 4});
    const auto missing_split = boarder::verify_replay(game, config, file).at("marker_estimate");
    if (!missing_split.at("first_split_seconds").is_null() || missing_split.at("finish_seconds") != 0.02)
        throw std::runtime_error("An unused middle slot masked the later marker or became a split time");

    fixture.save_marked(points, {0, 2, 4});
    const auto missing_start = boarder::verify_replay(game, config, file).at("marker_estimate");
    if (!missing_start.at("first_split_seconds").is_null() || !missing_start.at("finish_seconds").is_null())
        throw std::runtime_error("Unmarked start became an elapsed race time");

    fixture.save_marked(points, {2, 4, 3});
    const auto late_split = boarder::verify_replay(game, config, file);
    const auto unordered = boarder::read_replay_motion(game.require(file));
    if (late_split.at("markers") != json::array({2, 4, 3}) ||
        late_split.at("marker_estimate").at("first_split_seconds") != 0.02 ||
        late_split.at("marker_estimate").at("finish_seconds") != 0.01 ||
        boarder::replay_readout(unordered, 4).elapsed_ticks != 1)
        throw std::runtime_error("A late checkpoint was lost or moved the recorded finish");

    fixture.save_marked(points, {2, 3, 1});
    const auto early_finish = boarder::verify_replay(game, config, file);
    if (early_finish.at("markers") != json::array({2, 3, 1}) ||
        early_finish.at("marker_estimate").at("first_split_seconds") != 0.01 ||
        !early_finish.at("marker_estimate").at("finish_seconds").is_null())
        throw std::runtime_error("A finish marker before the start became an elapsed race time");

    const auto route = boarder::read_replay_motion(game.require(clip));
    const boarder::LiveGhostClock ghost(route.points);
    if (route.markers != std::vector{1u, 0u, 0u} || route.points.size() != 2 ||
        route.points.back().x != 2 || ghost.sample_at(1200) ||
        ghost.pair_at(1200).fraction != 1 || boarder::replay_velocity(route.points, 1).x != 0)
        throw std::runtime_error("A short timed clip lost gate slots or played the spare disk record");

    const auto snapshot = boarder::inspect_trajectory(game.require(single), true);
    if (snapshot.at("markers") != json::array({0, 0, 0}) || snapshot.at("last").at(0) != 1)
        throw std::runtime_error("Single-sample replay inspection dropped gate slots or used the spare pose");
}

void malformed(const Fixture& fixture) {
    std::vector<TrackPoint> points{{1, 0, 0}, {2, 0, 0}};
    fixture.save(points, 5);
    fs::copy_file(fixture.root / file, fixture.root / "other/replays/run.dat");
    fs::copy_file(fixture.root / file, fixture.root / "track/replays/sub/run.dat");
    const boarder::Installation game(fixture.root);
    std::vector<boarder::ReplayAnimation> clips;
    const auto replay = boarder::read_trajectory_data(game.require(file), true, &clips);
    if (clips.at(1).pose.first.first.index != 5 || replay.orientations.at(1)[1].y != 1 || replay.points.at(1).x != 2)
        throw std::runtime_error("Combined pose/position read lost alignment");
    auto rejects = [&](std::string_view path) {
        try { boarder::verify_replay(game, config, path); }
        catch (const std::runtime_error&) { return; }
        throw std::runtime_error("Invalid motion source accepted: " + std::string(path));
    };
    rejects("other/replays/run.dat");
    rejects("track/replays/sub/run.dat");
    rejects("track/replays/ai.dat");
    {
        // Header, two name bytes and one marker precede the first 109-byte sample.
        std::fstream data(fixture.root / file, std::ios::in | std::ios::out | std::ios::binary);
        data.seekp(30 + 108);
        data.put(1);
    }
    const auto contact = boarder::verify_replay(game, config, file).at("recorded_contact");
    if (contact.at("no_contact_samples") != 1 || contact.at("complete_gaps") != 0 ||
        !boarder::inspect_replay_pose(game.require(file), 0).at("no_contact").get<bool>())
        throw std::runtime_error("Leading no-contact sample treated as a complete jump");
    {
        std::fstream data(fixture.root / file, std::ios::in | std::ios::out | std::ios::binary);
        data.seekp(30 + 108);
        data.put(2);
    }
    rejects(file);
    fixture.save(points, 999);
    rejects(file);
    fixture.save(points, 1, -1);
    rejects(file);
    fixture.save_marked(points, {1, 0, 3});
    rejects(file);
    fixture.save_marked(points, {0, 0, 0, 0});
    rejects(file);
    points.back().x = std::numeric_limits<float>::quiet_NaN();
    fixture.save(points);
    rejects(file);
    fixture.save({points.front()});
    rejects(file);
}
} // namespace

int main() try {
    Fixture fixture;
    playback_pairs(fixture);
    recording_cut_readout();
    straight(fixture);
    arc_and_flight(fixture);
    partial_markers(fixture);
    malformed(fixture);
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
