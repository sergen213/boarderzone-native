#include "halfpipe_probe.hpp"
#include "installation.hpp"
#include "live_ride.hpp"
#include "path_report.hpp"
#include "review_actor.hpp"
#include "review_recording.hpp"
#include "rival_pilot.hpp"
#include "simulation_clock.hpp"
#include "world_config.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <utility>

namespace boarder {
namespace {
using nlohmann::json;

constexpr auto course = "data/levels/village/halfpipe/resource_config.txt";
constexpr auto character = "data/characters/akiko/plrcnf.txt";
constexpr auto board = "data/boards/board_1/boardcnf.txt";
constexpr auto weather = "night";

// Zero-based 100 Hz input ticks, start inclusive and end exclusive. The
// first charge is from the earlier recorded ride; after crossing the pipe
// the second charge takes off and lands on the opposing wall.
constexpr std::array approach{331u, 384u}, first_jump{440u, 515u}, second_jump{925u, 1000u};

bool has_wall_pairs(const Installation& game) {
    const auto objects = read_settings(game.require(course_content_directory(course) + "object_data.txt"));
    // The movement solver has fallback planes for absent markers. A ride
    // on those does not exercise both authored walls.
    return std::ranges::count(objects, std::string_view("Fixplane_Point"), &Setting::name) >= 4;
}

json finish_review(LiveRide& ride) {
    const auto crossing = ride.frame();
    const auto posted_times = ride.scored_times();
    const auto& review = ride.review();
    if (review.path.points.size() != crossing.tick || review.path.markers.size() != 1 ||
        review.path.markers.back() != crossing.tick - 1)
        throw std::runtime_error("Village Halfpipe did not capture the finish for review");

    SimulationClock clock;
    FinishRunout runout;
    runout.painted(clock.advance(SimulationClock::tick)); // The crossing paint counts toward runout.
    unsigned runout_ticks = 0;
    while (!runout.replay_due() && runout_ticks < 400) {
        ride.ride_out({});
        runout.painted(clock.advance(SimulationClock::tick));
        ++runout_ticks;
    }
    const auto& frame = ride.frame();
    if (!runout.replay_due() || runout_ticks < 299 || runout_ticks > 301 ||
        ride.scene_tick() != crossing.tick + runout_ticks || frame.position == crossing.position ||
        frame.phase != crossing.phase || frame.tick != crossing.tick || frame.elapsed != crossing.elapsed ||
        frame.results != crossing.results || ride.scored_times() != posted_times || !frame.score ||
        frame.score->total != crossing.score->total || frame.score->components != crossing.score->components ||
        review.path.points.size() != ride.scene_tick() || review.path.markers.back() != crossing.tick - 1)
        throw std::runtime_error("Village Halfpipe runout did not preserve the finish and reach review");

    ReviewActor replay(review.path);
    if (replay.step(1.f, RecoveryView{}, false, true) != ReviewStep::advanced || replay.frame().cursor != 1.f)
        throw std::runtime_error("Village Halfpipe review did not play the captured ride");
    return {{"from", "finish_runout"}, {"to", "review"}, {"runout_ticks", runout_ticks},
            {"finish_sample", review.path.markers.back()}, {"samples", review.path.points.size()}};
}

json play_halfpipe(const Installation& game) {
    if (!game.files().contains(course))
        return {{"status", "BLOCKED"}, {"course", course}, {"missing", course}};
    if (!has_wall_pairs(game))
        return {{"status", "BLOCKED"}, {"course", course},
                {"reason", "Village Halfpipe needs two complete pairs of wall markers"}};

    LiveRide ride(game, course, character, board, weather);
    const auto& frame = ride.frame();
    const auto has_gate = [&](RaceGate gate) {
        return std::ranges::find(ride.gates(), std::size_t(gate), &CourseGate::stage) != ride.gates().end();
    };
    if (!ride.uses_halfpipe() || frame.checkpoints || !has_gate(RaceGate::start) || !has_gate(RaceGate::finish))
        return {{"status", "BLOCKED"}, {"course", course},
                {"reason", "The inputs require a Halfpipe start and finish, without checkpoints"}};
    if (frame.released || frame.phase != RacePhase::awaiting_start || frame.score)
        throw std::runtime_error("Village Halfpipe did not enter the countdown");
    ride.enable_review();

    bool started = false;
    for (constexpr unsigned limit = 5000; frame.tick < limit && !frame.terminal();) {
        const auto held = [tick = frame.tick](const auto& range) { return tick >= range[0] && tick < range[1]; };
        const bool steer = held(approach);
        ride.step({.right = steer, .forward = steer, .jump = held(first_jump) || held(second_jump)});
        started |= frame.released && frame.phase == RacePhase::running;
        if (!frame.terminal() && frame.score)
            throw std::runtime_error("Village Halfpipe published its score before the finish");
    }
    if (!started || frame.phase != RacePhase::finished || !std::isfinite(frame.elapsed) ||
        !(frame.results.front() > 0) || frame.results.front() != frame.elapsed)
        throw std::runtime_error("The Village Halfpipe recording did not produce a timed finish");
    if (!frame.score || !std::isfinite(frame.score->total) || !(frame.score->total > 0) ||
        !std::ranges::all_of(frame.score->components, [](float value) { return std::isfinite(value); }))
        throw std::runtime_error("The Village Halfpipe timed finish did not post a positive judged score");

    auto report = ride.report();
    std::array<int, 2> landing_order{};
    std::size_t count = 0;
    for (const auto& hit : report.at("hits")) {
        const int side = hit.at("side").get<int>();
        const float alignment = hit.at("landing").get<float>();
        if ((side == 1 || side == 2) && hit.at("samples").get<unsigned>() > 0 &&
            !hit.at("fell").get<bool>() && alignment > 0 && std::isfinite(alignment)) {
            landing_order[count++] = side;
            if (count == landing_order.size()) break;
        }
    }
    if (landing_order != std::array{1, 2})
        throw std::runtime_error("Village Halfpipe did not land a trick on the first wall and then the opposite wall");
    auto transition = finish_review(ride);
    return {{"status", "PASS"}, {"course", course}, {"weather", weather}, {"character", character},
            {"board", board}, {"goofy", false},
            {"input_ticks_half_open", {{"right_forward", approach}, {"jump", {first_jump, second_jump}}}},
            {"tick", report.at("tick")}, {"elapsed", report.at("elapsed")}, {"results", report.at("results")},
            {"gate_ticks", report.at("gate_ticks")}, {"score", std::move(report.at("score"))},
            {"hits", std::move(report.at("hits"))}, {"landed_wall_order", landing_order},
            {"transition", std::move(transition)}};
}
} // namespace

nlohmann::json check_halfpipe_event(const Installation& game) {
    try {
        return play_halfpipe(game);
    } catch (const std::runtime_error& error) {
        constexpr std::string_view missing = "Missing game file: ";
        const std::string_view message = error.what();
        if (!message.starts_with(missing)) throw;
        return {{"status", "BLOCKED"}, {"course", course}, {"missing", message.substr(missing.size())}};
    }
}
} // namespace boarder
