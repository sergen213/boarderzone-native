#include "track_validation.hpp"
#include "course_project.hpp"
#include "installation.hpp"
#include "live_ride.hpp"
#include "new_downhill.hpp"
#include "review_recording.hpp"

#include <QTemporaryDir>
#include <nlohmann/json.hpp>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;

void write(const fs::path& path, std::string_view bytes) {
    fs::create_directories(path.parent_path());
    if (!std::ofstream(path, std::ios::binary).write(bytes.data(), bytes.size()))
        throw std::runtime_error("Cannot write " + path.string());
}

void rejects(const fs::path& root, std::string_view course, std::initializer_list<std::string_view> expected) {
    try {
        validate_trick_course(Installation(root), course);
    } catch (const std::runtime_error& error) {
        const std::string_view message(error.what());
        for (const auto part : expected)
            if (!message.contains(part)) throw std::runtime_error("Expected " + std::string(part) + " in: " + error.what());
        return;
    }
    throw std::runtime_error("Accepted a malformed trick venue: " + std::string(course));
}

void authored_trick_venues() {
    const QTemporaryDir temporary;
    if (!temporary.isValid()) throw std::runtime_error("Cannot create validation fixture");
    const fs::path root = temporary.path().toStdString();
    constexpr auto pipe = "data/levels/local-pipe/halfpipe/resource_config.txt";
    constexpr auto ramp = "data/levels/local-air/ramp/resource_config.txt";
    const auto pipe_contents = root / "Data/Levels/local-pipe/Halfpipe/Easy";
    const auto ramp_contents = root / "Data/Levels/local-air/Ramp/Easy";
    constexpr char heights[4 * (2 + 8 * 8)]{8, 0, 0, 0, 8, 0, 0, 0};
    write(root / "height.bin", {heights, sizeof(heights)});
    constexpr auto terrain = "binary_map_file=\"height.bin\"; height_map_delta_file=\"\"; height_map_pixel_size=16;";
    write(pipe_contents.parent_path() / "Resource_Config.txt", terrain);
    const auto judge = pipe_contents / "Judge.txt";
    const auto objects = pipe_contents / "Object_Data.txt";
    const auto cloudy = pipe_contents / "cloudy/Level_Data.txt";
    const auto night = pipe_contents / "night/Level_Data.txt";
    write(pipe_contents / "day/Level_Data.txt", "Variable { halfpipe=2; };");
    write(cloudy, "Variable { halfpipe=0; };");
    write(night, "Variable { stadium=1; };");
    write(objects, "Fixplane_Point { loc={20,0,90}; }; Fixplane_Point { loc={20,0,10}; };");
    rejects(root, pipe, {"judge.txt", "Add Judge.txt", "cloudy/level_data.txt", "night/level_data.txt",
                         "halfpipe = 1", "four Fixplane_Point markers"});

    write(cloudy, "Variable { halfpipe=1; };");
    write(night, "Variable { halfpipe=1; };");
    write(judge, "Rotation { flip=invalid; };");
    write(objects,
          "Fixplane_Point { loc={20,-100,90}; }; Fixplane_Point { loc={20,100,90}; };"
          "Fixplane_Point { loc={80,0,10}; }; Fixplane_Point { loc={80,0,90}; };");
    rejects(root, pipe, {"judge.txt", "Invalid judge value: flip", "markers 1 and 2", "distinct finite X/Z"});

    write(judge, "Pipe_Amplitude { max_height=12; };\n");
    write(objects,
          "Fixplane_Point { loc={20,0,90}; }; Fixplane_Point { loc={80,0,10}; };"
          "Fixplane_Point { loc={20,0,10}; }; Fixplane_Point { loc={80,0,90}; };");
    rejects(root, pipe, {"object_data.txt", "pairs touch, cross, or lie on the same line"});

    write(objects,
          "Fixplane_Point { loc={20,0,90}; }; Fixplane_Point { loc={20,0,10}; };"
          "Fixplane_Point { loc={180,0,10}; }; Fixplane_Point { loc={180,0,90}; };");
    rejects(root, pipe, {"object_data.txt", "outside the ride terrain"});

    write(objects,
          "Fixplane_Point { loc={20,-100,90}; }; Fixplane_Point { loc={10,100,10}; offset={10,0,0}; };"
          "Fixplane_Point { loc={80,0,90}; }; Fixplane_Point { loc={80,0,10}; };"
          "Fixplane_Point {}; "); // Reversed wall direction is advisory, and an extra marker is ignored.
    validate_trick_course(Installation(root), pipe);

    write(ramp_contents / "sunset/Level_Data.txt", "Variable { stadium=1; };");
    rejects(root, ramp, {"local-air/ramp/easy/judge.txt", "Add Judge.txt"});
    write(ramp_contents / "Judge.txt", "Bigair { flip=2; };\n");
    write(ramp_contents.parent_path() / "Resource_Config.txt", terrain);
    const Installation game(root);
    validate_trick_course(game, ramp);
    validate_trick_course(game, "data/levels/practice/tracks/easy/resource_config.txt");
}

// These are rider controls, not a recorded trajectory. The jump must survive
// terrain sampling, wall classification, judging and the finish transition.
RideActions controls(bool pipe, unsigned tick) {
    const auto held = [tick](unsigned begin, unsigned end) { return tick >= begin && tick < end; };
    if (!pipe) {
        const bool grab = held(1253, 1268);
        return {.left = grab, .trick = grab, .jump = held(1165, 1240)};
    }
    const bool approach = held(850, 895), cross = held(1430, 1590), grab = held(1303, 1318);
    return {.left = grab || cross, .right = approach, .forward = approach || cross,
            .trick = grab, .jump = held(1215, 1290) || held(1865, 1940)};
}

void ride_fresh_venue(CourseProject& studio, CourseMode mode) {
    const bool pipe = mode == CourseMode::Halfpipe;
    studio.create_downhill(pipe ? "studio_bowl" : "studio_kicker", {384, 30, mode});
    const auto game = studio.validate();
    const auto& config = studio.course();
    validate_trick_course(game, config);
    LiveRide ride(game, config, "data/characters/akiko/plrcnf.txt", "data/boards/board_1/boardcnf.txt", "night");
    ride.enable_review();
    const auto& frame = ride.frame();
    unsigned finish = 0;
    float total = 0;
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (attempt) ride.restart();
        while (!frame.terminal() && frame.tick < 4000)
            ride.step(controls(pipe, frame.tick));
        if (frame.phase != RacePhase::finished || !frame.score || !(frame.score->total > 0) || ride.recovery_count())
            throw std::runtime_error("New course did not reach a scored finish: " + config);
        const auto hits = ride.report().at("hits");
        if (hits.size() != (pipe ? 2u : 1u) || hits[0].at("grab_ratio") <= 0 ||
            hits[0].at("side") != (pipe ? 2 : 0) || (pipe && hits[1].at("side") != 1))
            throw std::runtime_error("Lost the grab or an opposing wall on " + config);
        for (const auto& hit : hits)
            if (hit.at("fell").get<bool>() || !(hit.at("landing").get<float>() > 0))
                throw std::runtime_error("Failed to land on " + config);
        if (attempt && (frame.tick != finish || frame.score->total != total))
            throw std::runtime_error("Retry changed the finish or score on " + config);
        finish = frame.tick;
        total = frame.score->total;
        for (int tick = 0; tick < 300; ++tick) ride.ride_out({});
        const auto& replay = ride.review().path;
        if (replay.points.size() != finish + 300 || replay.markers.size() != 1 ||
            replay.markers.front() != finish - 1 || !frame.score || frame.score->total != total)
            throw std::runtime_error("Review lost the finish or retained an earlier attempt: " + config);
    }
}

void stock_trick_venues(const fs::path& root) {
    const Installation game(root);
    for (const auto* venue : {"alpine", "forest", "village"})
        for (const auto* event : {"halfpipe", "ramp"})
            validate_trick_course(game, std::string("data/levels/") + venue + '/' + event + "/resource_config.txt");

    const QTemporaryDir project;
    if (!project.isValid()) throw std::runtime_error("Cannot create Studio project");
    CourseProject studio(root, "data/levels/village/tracks/easy/resource_config.txt", project.path().toStdString());
    ride_fresh_venue(studio, CourseMode::BigAir);
    ride_fresh_venue(studio, CourseMode::Halfpipe);
}
} // namespace

int main(int argc, char** argv) try {
    authored_trick_venues();
    for (int i = 1; i < argc; ++i) stock_trick_venues(argv[i]);
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
