#include "race_timing.hpp"
#include "record_book.hpp"
#include "installation.hpp"
#include "path_report.hpp"
#include "replay_metrics.hpp"
#include "trajectory.hpp"

#include <bit>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <random>
#include <stdexcept>
#include <nlohmann/json.hpp>

namespace {
using boarder::RaceGate;
using boarder::RacePhase;
using boarder::RaceTiming;
namespace fs = std::filesystem;

void detector() {
    const boarder::CourseGate gate{0, {0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, 0.5};
    if (!boarder::crosses_race_gate(gate, {50, 0, -1}, {50, 0, 1}) ||
        !boarder::crosses_race_gate(gate, {0, 0, 1}, {0, 0, -1}) ||
        !boarder::crosses_race_gate(gate, {0, 0, 0}, {0, 0, 1}) ||
        !boarder::crosses_race_gate(gate, {0, 0, -1}, {0, 0, 0}))
        throw std::runtime_error("Detector incorrectly clipped to the quad, direction or open endpoints");
    if (boarder::crosses_race_gate(gate, {90, 0, -1}, {90, 0, 0}) ||
        boarder::crosses_race_gate(gate, {0, 0, -1}, {0, 0, 91}) ||
        boarder::crosses_race_gate(gate, {0, 0, 0}, {1, 0, 0}) ||
        boarder::crosses_race_gate(gate, {0, 0, 1}, {0, 0, 2}))
        throw std::runtime_error("Detector accepted out-of-radius, parallel or same-side travel");

    // Every coordinate is exactly representable in a recorded float. Adding
    // X first rounds just inside the radius; adding it last gives exactly 90².
    if (boarder::crosses_race_gate(gate, {0, 0, -1}, {0x1.67fffep+6, 0x1.c74p-11, 0x1.2f7eccp-5}))
        throw std::runtime_error("Gate radius rounded inward at the strict boundary");

    auto tilted = gate;
    tilted.normal = {.5, .5, .70710677f};
    const glm::dvec3 tangent{2, -2, 0x1p-56};
    if (boarder::crosses_race_gate(tilted, {}, tangent))
        throw std::runtime_error("Parallel travel survived cancellation in the gate projection");
    tilted.center = tangent;
    if (!boarder::crosses_race_gate(tilted, {}, {-1, 0, 0}))
        throw std::runtime_error("Rounded center products moved a gate endpoint off the plane");

    tilted.center = {0, 0, 1};
    tilted.normal = {0x1p-80, 0, 1};
    if (!boarder::crosses_race_gate(tilted, {}, {0x1p-80, 0, 0}))
        throw std::runtime_error("Projection narrowed before the parallel test");
}

void countdown() {
    RaceTiming timer({0, 0.01f, 0.01f, 0.02f, 0.02f}, 0);
    if (!timer.ready_visible() || timer.go_visible()) throw std::runtime_error("Incorrect ready prompt");
    timer.step();
    if (timer.ready_visible() || !timer.go_visible()) throw std::runtime_error("Incorrect ready-to-go boundary");
    timer.step();
    if (timer.go_visible() || timer.player_released() || timer.seconds_to_release() != 0)
        throw std::runtime_error("Released at equality");
    timer.step();
    if (!timer.player_released() || timer.phase() != RacePhase::awaiting_start || timer.elapsed_seconds() != 0)
        throw std::runtime_error("Release must not start the race clock");

    RaceTiming delayed({0, 0.01f, 0.01f, 0.02f, 0.02f, 0.01f, 0.04f}, 0);
    delayed.step(std::array{RaceGate::start}); // another participant triggered the shared start
    if (!delayed.ready_visible() || delayed.player_released() || delayed.elapsed_seconds() != 0.01f ||
        std::abs(delayed.seconds_to_release() - .05f) > 1e-7f)
        throw std::runtime_error("Shared start or independent countdown delay lost");
}

void splits() {
    RaceTiming timer({0, 0, 0, 0, 0}, 2);
    timer.step(std::array{RaceGate::finish});
    timer.step(std::array{RaceGate::start, RaceGate::checkpoint_one});
    timer.step(std::array{RaceGate::checkpoint_two, RaceGate::start});
    if (timer.elapsed_seconds() != 0.02f || timer.results()[1] != 0)
        throw std::runtime_error("Zero-time split passed, early finish counted or restart changed time");
    timer.step(std::array{RaceGate::checkpoint_one});
    timer.step(std::array{RaceGate::checkpoint_one, RaceGate::checkpoint_two});
    timer.step(std::array{RaceGate::finish});
    timer.step(std::array{RaceGate::finish, RaceGate::start});
    if (timer.phase() != RacePhase::finished || timer.results()[0] != 0.02f || timer.results()[1] != 0.03f ||
        timer.results()[2] != 0.04f || timer.elapsed_seconds() != 0.04f || timer.after_finish_seconds() != 0.02f)
        throw std::runtime_error("Split, finish or post-finish clock shifted");

    RaceTiming qualifier({0, 0, 0, 0, 0}, 2, boarder::RaceDistance::FirstCheckpoint);
    qualifier.step(std::array{RaceGate::start});
    qualifier.step(std::array{RaceGate::checkpoint_two});
    if (qualifier.phase() != RacePhase::running) throw std::runtime_error("Qualified out of order");
    qualifier.step(std::array{RaceGate::checkpoint_one});
    qualifier.step(std::array{RaceGate::finish});
    if (qualifier.phase() != RacePhase::finished || qualifier.elapsed_seconds() != .02f ||
        qualifier.results()[0] != .02f || qualifier.results()[1] != 0 || qualifier.results()[2] != 0)
        throw std::runtime_error("Time qualifier did not end at the first split");

    RaceTiming early({0, 0, 0, 0, 0}, 1, boarder::RaceDistance::FirstCheckpoint);
    if (early.cross(RaceGate::checkpoint_one)) throw std::runtime_error("Qualified before movement release");
    early.step();
    if (early.cross(RaceGate::finish) || !early.cross(RaceGate::checkpoint_one) || early.cross(RaceGate::start))
        throw std::runtime_error("The qualifier inherited the finish gate's running-clock requirement");
    early.step();
    if (early.phase() != RacePhase::finished || early.elapsed_seconds() != 0 || early.after_finish_seconds() != .01f)
        throw std::runtime_error("A zero-time qualifier did not enter runout");

    RaceTiming missed({0, 0, 0, 0, 0}, 2);
    missed.step(std::array{RaceGate::start});
    missed.step(std::array{RaceGate::checkpoint_one});
    missed.step(std::array{RaceGate::finish});
    if (missed.phase() != RacePhase::missed_checkpoint || missed.results()[0] != 0 || missed.results()[2] != 0 ||
        missed.elapsed_seconds() != 0.02f || missed.after_finish_seconds() != 0.01f)
        throw std::runtime_error("Incomplete finish did not clear results and stop the timer");

    // An earlier finish placement clears a split; later planes in that
    // same sweep can repopulate it, but cannot change the failed result.
    missed.step(std::array{RaceGate::checkpoint_one, RaceGate::checkpoint_two, RaceGate::finish});
    if (missed.phase() != RacePhase::missed_checkpoint || missed.results()[0] != .02f ||
        missed.results()[1] != .02f || missed.results()[2] != 0 || missed.elapsed_seconds() != .02f)
        throw std::runtime_error("Runout split writes restarted or repaired a missed finish");

    RaceTiming trailing({0, 0, 0, 0, 0}, 2);
    trailing.step(std::array{RaceGate::start});
    trailing.step(std::array{RaceGate::checkpoint_one});
    trailing.time_out();
    trailing.step(std::array{RaceGate::checkpoint_two, RaceGate::finish});
    if (trailing.phase() != RacePhase::timed_out || trailing.elapsed_seconds() != .02f ||
        trailing.results()[0] != .01f || trailing.results()[1] != 0 || trailing.results()[2] != 0 ||
        trailing.after_finish_seconds() != 0)
        throw std::runtime_error("Field timeout lost a real split or started the rider's finish runout");
}

void finish_readouts() {
    // US Village Easy, Akiko: first accepted crossings in the keyboard run.
    constexpr unsigned start = 399, finish = 18647;
    RaceTiming timer({0, 0, 0, 0, 0}, 2);
    timer.cross(RaceGate::start);
    for (unsigned tick = start; tick < finish; ++tick) {
        if (tick == 3325) timer.cross(RaceGate::checkpoint_one);
        if (tick == 14089) timer.cross(RaceGate::checkpoint_two);
        timer.step();
    }
    timer.cross(RaceGate::finish);
    const float score = boarder::time_attack_seconds(timer.elapsed_seconds());
    if (timer.phase() != RacePhase::finished || boarder::centiseconds(timer.elapsed_seconds()) != 18245 ||
        score != 182.45f || boarder::standings_clock(score) != "03:02,44")
        throw std::runtime_error("Live timer, saved finish and Time Attack standings must retain separate precision");

    // The replay is timed by markers, not by either race result. At a
    // quarter second the displayed float reaches .25 just before the blink.
    if (boarder::ReplayClock(finish - start).displayed_centiseconds() != 18247 ||
        boarder::ReplayClock(25).displayed_centiseconds() != 25 || boarder::ReplayClock(25).blink() ||
        !boarder::ReplayClock(26).blink())
        throw std::runtime_error("Replay clock lost the original marker conversion or blink boundary");
}

struct Fixture {
    fs::path root = fs::temp_directory_path() / ("boarder-timing-" + std::to_string(std::random_device{}()));
    const std::string track = "data/levels/hill/tracks/red/";
    const std::string recording = track + "replays/replay_1.dat";
    explicit Fixture(std::initializer_list<unsigned> markers = {2, 5, 8}) {
        if (!fs::create_directory(root)) throw std::runtime_error("Cannot create timing fixture");
        fs::create_directories(root / track / "replays");
        fs::create_directories(root / "data/levels/other/tracks/red");
        std::ofstream(root / "data/levels/other/tracks/red/resource_config.txt") << "binary_map_file=\"flat.bin\";";
        fs::create_directories(root / "data/general");
        fs::create_directories(root / "saved_data");
        std::ofstream(root / "data/general/Object_Classes.txt") <<
            "Player { get_ready_start_time=0; get_ready_end_time=0.01; go_start_time=0.01;"
            "go_end_time=0.02; player_start_time=0.01; };";
        std::ofstream(root / track / "resource_config.txt") <<
            "binary_map_file=\"flat.bin\"; binary_map_scale=1; height_map_pixel_size=16; height_map_delta_file=\"flat.bin\";";
        std::ofstream grid(root / "flat.bin", std::ios::binary);
        for (unsigned value : {2, 2, 0, 0, 0, 0}) word(grid, value);
        std::ofstream(root / track / "Object_Data.txt") <<
            "Start_Point { loc={1,0,0.5}; }; Check_Point_1 { loc={1,0,2.75}; };"
            "Check_Point_2 { loc={1,0,4}; }; Finish_Point { loc={1,0,6.25}; };";
        std::ofstream(root / "saved_data/Hill_Tracks_Red_high_times.txt") <<
            "{\"y\",0.03,0.04,0.07,\"\",\"\",1,\"x\",0.01,0.02,0.03,\"\",\"\",0,"
            "\"z\",0.01,0.02,0.05,\"\",\"\",1}";
        std::ofstream data(root / recording, std::ios::binary);
        for (unsigned value : {5u, 10u, 2u, 1u, unsigned(markers.size()), 4u}) word(data, value);
        data.write("x", 2);
        for (unsigned marker : markers) word(data, marker);
        for (int index = 0; index < 10; ++index) {
            word(data, 1);
            for (int field = 0; field < 10; ++field) word(data, 0);
            word(data, std::bit_cast<unsigned>(1.f));
            word(data, 0);
            word(data, std::bit_cast<unsigned>(index ? float(index - 1) : 0.f));
            for (int field = 0; field < 9; ++field) word(data, std::bit_cast<unsigned>(field % 4 ? 0.f : 1.f));
            for (int field = 0; field < 17; ++field) data.put(0);
        }
        for (int byte = 0; byte < 109; ++byte) data.put(0);
    }
    static void word(std::ostream& data, unsigned value) {
        for (int shift = 0; shift < 32; shift += 8) data.put(static_cast<char>(value >> shift));
    }
    ~Fixture() {
        std::error_code error;
        fs::remove_all(root, error);
    }
};

void recording() {
    const Fixture fixture;
    const boarder::Installation game(fixture.root);
    const auto report = boarder::inspect_race_timing(game, fixture.track + "resource_config.txt", fixture.recording);
    const auto& timer = report.at("timer_estimate");
    const auto& times = report.at("comparisons");
    if (timer.at("phase") != "finished" || timer.at("countdown").at("motion_minus_release_ticks") != 0 ||
        report.at("score_reference").at("same_rider") != false ||
        report.at("score_reference").at("row") != 0 ||
        times.at("check_point_1").at("marker_minus_tick") != 1 ||
        times.at("check_point_1").at("marker_minus_prediction") != 0 ||
        times.at("check_point_1").at("plane_hits") != 2 ||
        times.at("check_point_1").at("predicted_score_centiseconds") != 2 ||
        times.at("check_point_1").at("markers_match_score") != true ||
        times.at("check_point_1").at("ticks_match_score") != false ||
        times.at("check_point_2").contains("marker_elapsed_ticks") ||
        times.at("check_point_2").at("ticks_match_score") != false ||
        times.at("finish_point").at("markers_match_score") != false ||
        times.at("finish_point").at("elapsed_ticks") != 6)
        throw std::runtime_error("Gate timing was conflated with a marker or a different rider's score");
    const auto table = boarder::RecordBook(game, fixture.track + "resource_config.txt", {}).clocks();
    const auto place = boarder::time_attack_placement(table, 0.061f);
    if (place.position != 3 || place.replay_slot != 1 || boarder::time_attack_target(table)[2] != .03f ||
        !boarder::RecordBook(game, "data/levels/other/tracks/red/resource_config.txt", {}).clocks().empty())
        throw std::runtime_error("Stored times and replay-enabled scores must rank independently");

    {
        std::fstream file(fixture.root / fixture.recording, std::ios::in | std::ios::out | std::ios::binary);
        file.seekp(24 + 2 + 4); // The middle gate slot was never written.
        Fixture::word(file, 0);
    }
    const auto partial = boarder::inspect_race_timing(game, fixture.track + "resource_config.txt", fixture.recording);
    const auto& partial_split = partial.at("comparisons").at("check_point_1");
    if (partial_split.at("accepted_tick") != 4 || partial_split.contains("marker_minus_prediction") ||
        partial_split.contains("marker_elapsed_ticks") || partial_split.contains("markers_match_score"))
        throw std::runtime_error("A blank marker changed the predicted crossing or passed as a measured split");

    {
        std::fstream file(fixture.root / fixture.recording, std::ios::in | std::ios::out | std::ios::binary);
        file.seekp(24 + 2 + 4);
        Fixture::word(file, 1); // Keep a split marker earlier than the recorded start.
    }
    const auto unordered = boarder::inspect_race_timing(game, fixture.track + "resource_config.txt", fixture.recording);
    const auto& unordered_split = unordered.at("comparisons").at("check_point_1");
    if (unordered_split.at("accepted_tick") != 4 || unordered_split.at("marker_minus_prediction") != -4 ||
        unordered_split.contains("marker_elapsed_ticks") || unordered_split.contains("markers_match_score"))
        throw std::runtime_error("A marker before the recorded start lost its diagnostic or became a split time");

    // The second checkpoint is present but the first is missing. The split
    // clock rejects it; the score entry still takes its last crossing.
    std::ofstream(fixture.root / fixture.track / "Object_Data.txt") <<
        "Start_Point { loc={1,0,0.5}; }; Check_Point_2 { loc={1,0,4}; }; Finish_Point { loc={1,0,6.25}; };";
    const auto missed = boarder::inspect_race_timing(game, fixture.track + "resource_config.txt", fixture.recording);
    const auto& split = missed.at("comparisons").at("check_point_2");
    if (missed.at("timer_estimate").at("phase") != "missed_checkpoint" || split.contains("accepted_tick") ||
        split.at("plane_hits") != 3 || split.at("predicted_score_centiseconds") != 4 ||
        missed.at("comparisons").at("finish_point").at("predicted_score_centiseconds") != 5)
        throw std::runtime_error("An invalid finish erased standings writes or accepted an out-of-order split");
}

void shared_marker() {
    const Fixture fixture;
    const boarder::Installation game(fixture.root);
    const auto objects = fixture.root / fixture.track / "Object_Data.txt";
    const auto compare = [&] {
        return boarder::inspect_race_timing(game, fixture.track + "resource_config.txt", fixture.recording)
            .at("comparisons");
    };

    // Both final planes fire only on sample 9. The DAT still says 8, so
    // only the last writer should report a one-sample discrepancy.
    const char* course = "Start_Point { loc={1,0,0.5}; }; Check_Point_1 { loc={1,0,2.75}; };"
                         "Check_Point_2 { loc={1,0,4}; };";
    const char* finish = "Finish_Point { loc={1,0,7.5}; };";
    const char* duplicate = "Check_Point_2 { loc={1,0,7.5}; };";
    std::ofstream(objects) << course << finish << duplicate;
    const auto checkpoint_last = compare();
    if (checkpoint_last.at("check_point_2").at("marker_minus_prediction") != -1 ||
        checkpoint_last.at("check_point_2").at("marker_minus_tick") != 3 ||
        checkpoint_last.at("finish_point").at("accepted_tick") != 9 ||
        checkpoint_last.at("finish_point").contains("markers_match_score") ||
        checkpoint_last.at("finish_point").contains("marker_minus_prediction"))
        throw std::runtime_error("A later checkpoint write was attributed to the latched finish");

    std::ofstream(objects) << course << duplicate << finish;
    const auto finish_last = compare();
    if (finish_last.at("finish_point").at("marker_minus_prediction") != -1 ||
        finish_last.at("check_point_2").contains("marker_minus_prediction"))
        throw std::runtime_error("Equal-tick marker writes ignored gate placement order");

    // No start: the finish callback still writes on both samples 8 and 9.
    std::ofstream(objects) << "Start_Point { loc={1,0,12}; }; Check_Point_2 { loc={1,0,4}; };"
                              "Finish_Point { loc={1,0,6.25}; };";
    const auto early = compare();
    const auto& rejected = early.at("finish_point");
    if (rejected.at("marker_minus_prediction") != -1 || rejected.contains("marker_minus_tick") ||
        rejected.contains("marker_elapsed_ticks") || rejected.contains("markers_match_score") ||
        early.at("start_point").contains("marker_minus_prediction"))
        throw std::runtime_error("An unstarted finish lost its marker or acquired a race time");
}

void finish_only_marker() {
    const Fixture fixture({8});
    std::ofstream(fixture.root / fixture.track / "Object_Data.txt") <<
        "Start_Point { loc={1,0,0.5}; }; Finish_Point { loc={1,0,6.25}; };";
    const boarder::Installation game(fixture.root);
    const auto report = boarder::inspect_race_timing(game, fixture.track + "resource_config.txt", fixture.recording);
    const auto& rows = report.at("comparisons");
    if (rows.at("finish_point").at("marker_minus_prediction") != 0 ||
        rows.at("finish_point").contains("marker_elapsed_ticks") ||
        rows.at("start_point").contains("marker_minus_prediction") ||
        rows.at("check_point_1").contains("marker_minus_prediction") ||
        rows.at("check_point_2").contains("marker_minus_prediction"))
        throw std::runtime_error("A course without checkpoints must reserve its only marker for the finish");
}

void ghost() {
    const Fixture fixture;
    const boarder::Installation game(fixture.root);
    const auto config = fixture.track + "resource_config.txt";
    auto replay = boarder::read_trajectory_data(game.require(fixture.recording));
    const auto grid = boarder::read_terrain(game, config);
    const auto countdown = boarder::read_race_countdown(game);
    const auto read_gates = [&] {
        return boarder::read_course_gates(game.require(fixture.track + "object_data.txt"), grid);
    };
    const auto measure = [&] { return boarder::ghost_timing(read_gates(), countdown, replay); };
    const auto measure_numbered = [&] { return boarder::numbered_ghost_timing(read_gates(), countdown, replay); };
    const auto timing = measure();
    if (timing.checkpoints != 2 || timing.release_tick != 2 || timing.start_tick != 2 || timing.finish_tick != 8 ||
        timing.results[0] != 0.02f || timing.results[1] != 0.03f ||
        timing.results[2] < 0.05999f || timing.results[2] > 0.06001f)
        throw std::runtime_error("Ghost splits must latch the first accepted crossing, not the refreshed marker");
    if (timing.delta_centiseconds(0, 0.031f) != 2 || timing.delta_centiseconds(1, 0.01f) != -2 ||
        timing.delta_centiseconds(2, timing.results[2]) != 0)
        throw std::runtime_error("Ghost gap must subtract the two displayed clocks");

    auto reject = [&](const char* message, bool numbered = false) {
        try {
            if (numbered) measure_numbered();
            else measure();
        } catch (const std::runtime_error&) {
            return;
        }
        throw std::runtime_error(message);
    };
    replay.tags.assign(replay.points.size(), 1);
    reject("Accepted an AI path as a ghost");
    reject("Accepted an AI path in a numbered slot", true);
    replay.tags.clear();
    replay.markers = {1, 4, 9};
    reject("Accepted a ghost with the wrong gate markers");
    const auto numbered = measure_numbered();
    if (!numbered || numbered->checkpoints != timing.checkpoints || numbered->release_tick != timing.release_tick ||
        numbered->start_tick != timing.start_tick || numbered->finish_tick != timing.finish_tick ||
        numbered->results != timing.results)
         throw std::runtime_error("Numbered ghost did not use measured crossings for its splits and finish");
 
     replay.markers = {2, 0, 8};
     reject("Approved a partially marked recording for native ghost promotion");
     const auto incomplete = measure_numbered();
     if (!incomplete || incomplete->results != timing.results)
         throw std::runtime_error("An unset marker suppressed an otherwise playable numbered ghost's comparison");
 
     replay.markers.clear();
     const auto markerless = measure_numbered();
     if (!markerless || markerless->results != timing.results)
         throw std::runtime_error("A markerless numbered ghost lost its playable comparison time");
     replay.path_tags[1] = 1;
     reject("Accepted a tag-only AI path as a markerless numbered ghost", true);
     replay.path_tags[1] = 0;
 
     // Without its pair, the final sample remains visible in the DAT
     // inspector but never plays as a named live ghost pose.
     replay.markers = {2, 5, 8};
     const auto last = replay.points.back();
     replay.points.pop_back();
     if (measure().finish_tick != 8 || measure_numbered())
         throw std::runtime_error("A numbered ghost finished on an unplayed final sample");
     replay.points.push_back(last);
     const auto before_finish = replay.points[6];
     replay.points[6] = {};
     if (measure_numbered())
         throw std::runtime_error("A numbered ghost finished beyond its zero-segment hold");
     replay.points[6] = before_finish;
 
     replay.markers = {2, 5, 11};
    reject("Accepted a numbered ghost marker past the sample count", true);
    replay.markers = {2, 5, 4};
    reject("Promoted a native ghost with unordered markers");
    const auto unordered = measure_numbered();
    if (!unordered || unordered->start_tick != timing.start_tick || unordered->finish_tick != timing.finish_tick ||
        unordered->results != timing.results)
        throw std::runtime_error("Unordered markers changed a numbered ghost's measured time");
     replay.markers.pop_back();
     reject("Accepted too few markers for this course");
     const auto partial_markers = measure_numbered();
     if (!partial_markers || partial_markers->results != timing.results)
         throw std::runtime_error("A numbered ghost's comparison time depended on its marker count");
     replay.markers.push_back(8);
    replay.points[4].x = replay.points[5].x = 100;
    reject("Accepted a finish with a missed checkpoint");
    if (measure_numbered())
        throw std::runtime_error("Produced comparison times for a numbered ghost that missed a checkpoint");
    replay.points[4].x = replay.points[5].x = 1;

    const auto objects = fixture.root / fixture.track / "Object_Data.txt";
    // A second placement of the highest checkpoint crosses at sample 9,
    // while the finish plane still intersects. Its repeated callback is
    // suppressed, but the checkpoint rewrites the shared marker slot.
    std::ofstream(objects, std::ios::app) <<
        "Safe_Plane { loc={1,0,3}; }; Collision_Plane { loc={1,0,5}; };"
        "Check_Point_2 { loc={1,0,7.5}; };";
    reject("Accepted a stale finish marker after another checkpoint crossing");
    replay.markers.back() = 9;
    const auto repeated = measure();
    if (repeated.finish_tick != 8 || repeated.results != timing.results)
        throw std::runtime_error("A repeated checkpoint changed the actual finish or the split clock");

    // Finish overwrites the last marker even when it belongs to the start.
    const char* endpoints = "Start_Point { loc={1,0,1.5}; }; Finish_Point { loc={1,0,6.25}; };";
    std::ofstream(objects) << endpoints << "Check_Point_1 { loc={1,0,2.75}; };";
    replay.markers = {3, 8};
    const auto one = measure();
    if (one.release_tick != 2 || one.start_tick != 3 || one.checkpoints != 1 ||
        one.results[0] != 0.01f || one.results[1] <= one.results[0])
        throw std::runtime_error("Ghost countdown, start and single-checkpoint timing were conflated");
    std::ofstream(objects) << endpoints;
    replay.markers = {8};
    const auto none = measure();
    if (none.checkpoints != 0 || none.results[0] != one.results[1] || none.finish_tick != 8)
        throw std::runtime_error("Ghost finish was lost on a course without checkpoints");
    // A release at sample one already has a primed two-position history.
    std::ofstream(objects) << "Start_Point { loc={1,0,0.5}; }; Finish_Point { loc={1,0,6.25}; };";
    replay.points[1].z = 1;
    const auto gates = boarder::read_course_gates(objects, grid);
    const auto early = boarder::ghost_timing(gates, {}, replay);
    if (early.start_tick != 1 || early.finish_tick != 8 || early.results[0] <= none.results[0])
        throw std::runtime_error("The first released movement was ignored until two recording samples had elapsed");
    replay.points[1].z = 0;
    std::ofstream(objects) << endpoints;
    replay.points.resize(8);
    replay.markers.back() = 7;
    reject("Accepted a ghost that stopped before the finish");
    if (measure_numbered())
        throw std::runtime_error("Produced comparison times for a numbered ghost that stopped before the finish");
     replay.markers.back() = 9;
     reject("Accepted a malformed numbered ghost that stopped before the finish", true);
     replay.points.resize(1);
     replay.markers = {0, 0, 0};
     if (measure_numbered())
         throw std::runtime_error("A valid one-pose numbered ghost posted a finish time");
 }

// Optional: original, unmodified course data. A player may have replaced
// the stored leaderboard without replacing the shipped ghost recording.
void installed(const fs::path& root) {
    const boarder::Installation game(root);
    unsigned recordings = 0, ghosts = 0, markers = 0, same_rider = 0;
    std::size_t samples = 0, no_contact = 0, gaps = 0;
    for (const auto& [config, path] : game.files()) {
        if (!config.starts_with("data/levels/") || !config.ends_with("/resource_config.txt")) continue;
        const auto dir = boarder::course_content_directory(config) + "replays/";
        for (const auto& [file, source] : game.files()) {
            if (!file.starts_with(dir) || !file.ends_with(".dat") || file.find('/', dir.size()) != file.npos) continue;
            const auto timing = boarder::inspect_race_timing(game, config, file);
            const auto motion = boarder::verify_replay(game, config, file);
            const auto& contact = motion.at("recorded_contact");
            ++recordings;
            samples += timing.at("samples").get<std::size_t>();
            no_contact += contact.at("no_contact_samples").get<std::size_t>();
            gaps += contact.at("complete_gaps").get<std::size_t>();
            if (!std::string_view(file).substr(dir.size()).starts_with("replay_")) continue;
            ++ghosts;
            const auto& timer = timing.at("timer_estimate");
            if (timer.at("phase") != "finished" || timer.at("countdown").at("motion_minus_release_ticks") != 0)
                throw std::runtime_error("Incorrect start or finish in " + file);
            const auto& events = timing.at("comparisons");
            for (const auto* gate : {"start_point", "check_point_1", "finish_point"}) {
                if (events.at(gate).at("marker_minus_prediction") != 0)
                    throw std::runtime_error("Incorrect " + std::string(gate) + " marker in " + file);
                ++markers;
            }
            const auto& score = timing.at("score_reference");
            if (score.is_null() || !score.at("same_rider").get<bool>()) continue;
            for (const auto* gate : {"check_point_1", "check_point_2", "finish_point"})
                if (events.at(gate).at("prediction_matches_score") != true)
                    throw std::runtime_error("Incorrect " + std::string(gate) + " score in " + file);
            ++same_rider;
        }
    }
    if (!ghosts || !same_rider) throw std::runtime_error("No stock downhill scores to compare");
    std::cout << recordings << " recordings, " << samples << " samples, " << no_contact << " without contact, "
              << gaps << " complete gaps, " << ghosts << " finishes, " << markers << " exact markers, "
              << same_rider << " matching rider score rows, " << ghosts - same_rider << " rows not comparable\n";
}
} // namespace

int main(int argc, char** argv) try {
    detector();
    countdown();
    splits();
    finish_readouts();
    recording();
    shared_marker();
    finish_only_marker();
    ghost();
    for (int i = 1; i < argc; ++i) installed(argv[i]);
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
