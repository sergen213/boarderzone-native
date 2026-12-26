#include "installation.hpp"
#include "replay_metrics.hpp"
#include "trajectory.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <fstream>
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

    void save(const std::vector<TrackPoint>& points, unsigned clip = 1, float axis = 1) const {
        std::ofstream stream(root / file, std::ios::binary);
        word(stream, 5);
        word(stream, points.size());
        for (auto field : {2, 1, 1, 4}) word(stream, field);
        stream.write("a", 2);
        word(stream, points.size()); // boundary marker, not a finish time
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
    points.back().x = std::numeric_limits<float>::quiet_NaN();
    fixture.save(points);
    rejects(file);
    fixture.save({points.front()});
    rejects(file);
}
} // namespace

int main() try {
    Fixture fixture;
    straight(fixture);
    arc_and_flight(fixture);
    malformed(fixture);
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
