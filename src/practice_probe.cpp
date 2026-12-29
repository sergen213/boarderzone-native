#include "practice_probe.hpp"
#include "diagnostic_pilot.hpp"
#include "live_ride.hpp"
#include "menu_data.hpp"
#include "path_report.hpp"
#include "record_book.hpp"
#include "trajectory.hpp"

#include <algorithm>
#include <array>
#include <nlohmann/json.hpp>
#include <optional>
#include <stdexcept>

namespace boarder {
namespace {
constexpr auto course = "data/levels/practice/tracks/easy/resource_config.txt";
constexpr auto player = "data/characters/akiko/plrcnf.txt";
constexpr auto board = "data/boards/board_1/boardcnf.txt";
constexpr auto weather = "night";
constexpr auto menu = "ID_PRACTISE_MENU_SEQUENCE";
constexpr auto event = "ID_PRACTISE_RACE";
constexpr unsigned tick_limit = 22000;

void step(LiveRide& ride, DiagnosticPilot& pilot) {
    const auto& frame = ride.frame();
    const auto command = pilot.steer(frame.tick, frame);
    ride.step(command.keys, command.recover);
}

bool permits_records(const Installation& game) {
    try {
        const RecordBook book(game, course, {});
    } catch (const std::runtime_error& error) {
        if (std::string_view(error.what()) == "No records for this course type") return false;
        throw;
    }
    return true;
}
} // namespace

nlohmann::json check_practice_event(const Installation& game) try {
    // Mode 0 is the main-menu Practice, not a Championship training heat.
    const auto sequence = menu_sequence(game, menu);
    if (sequence.size() < 2 || sequence.back() != event)
        throw std::runtime_error("The authored Practice sequence does not launch standalone Practice");
    const auto guide = course_content_directory(course) + "replays/guide.dat";
    const auto line = read_trajectory(game.require(guide));
    LiveRide ride(game, course, player, board, weather);
    const auto gates = ride.gates();
    std::array<unsigned, 4> gate_counts{};
    for (const auto& gate : gates) ++gate_counts.at(gate.stage);
    if (gate_counts != std::array{1u, 1u, 2u, 2u})
        return {{"status", "BLOCKED"}, {"course", course},
                {"reason", "The measured route needs the stock Practice gate layout"},
                {"missing", "One start, one first split, two alternate second splits, two alternate finishes"},
                {"authored_gate_counts", gate_counts}};

    const auto& frame = ride.frame();
    const auto spawn = frame.position;
    const auto at_start = [&] {
        return frame.tick == 0 && !frame.released && frame.phase == RacePhase::awaiting_start &&
               frame.position == spawn && frame.elapsed == 0.f && frame.results == std::array<float, 3>{} &&
               !frame.score && std::ranges::all_of(ride.gate_ticks(), [](int tick) { return tick == -1; });
    };
    if (!at_start()) throw std::runtime_error("Practice did not enter the authored start and countdown");

    // The installed Guide supplies steering targets to the shared keyboard driver.
    // Its samples never supply the player's transforms, clock, gate state or inputs.
    DiagnosticPilot pilot(line);
    std::optional<LiveFrame> motion;
    unsigned released = 0;
    for (bool ready = false, go = false; frame.tick < tick_limit && !frame.terminal();) {
        step(ride, pilot);
        ready |= frame.ready;
        go |= frame.go;
        if (frame.released && !released) {
            if (!ready || !go) throw std::runtime_error("Practice released without both countdown prompts");
            released = frame.tick;
        }
        if (!motion && frame.released && frame.phase == RacePhase::running && frame.elapsed >= 1.f &&
            frame.position != spawn && frame.speed > 0.f)
            motion = frame;
    }
    const auto splits = frame.results;
    if (!released || !motion || frame.phase != RacePhase::finished || frame.checkpoints != 2 ||
        !(0.f < splits[0] && splits[0] < splits[1] && splits[1] < splits[2] && splits[2] == frame.elapsed))
        throw std::runtime_error("Practice did not start, move and cross both checkpoints and the finish within 22000 ticks");

    const auto finish = frame.tick;
    const auto crossed = ride.gate_ticks();
    std::array<int, 4> crossing_ticks{-1, -1, -1, -1};
    for (std::size_t i = 0; i < gates.size(); ++i)
        crossing_ticks[gates[i].stage] = std::max(crossing_ticks[gates[i].stage], crossed[i]);
    if (!(0 <= crossing_ticks[0] && crossing_ticks[0] < crossing_ticks[1] && crossing_ticks[1] < crossing_ticks[2] &&
          crossing_ticks[2] < crossing_ticks[3] && crossing_ticks[3] == int(finish) - 1))
        throw std::runtime_error("Practice did not finish through the authored gates in order");

    // Both original hosts' Practice result callbacks (0040e040/0040e050)
    // return without posting a record. Practice has no book or ghost slot.
    if (frame.score || permits_records(game))
        throw std::runtime_error("Practice allowed a judged score or record/ghost award");
    ride.step({.forward = true}, true);
    if (frame.phase != RacePhase::finished || frame.tick != finish || frame.results != splits)
        throw std::runtime_error("A completed Practice run accepted live input");

    ride.restart();
    if (!at_start()) throw std::runtime_error("Practice restart retained the previous run");
    DiagnosticPilot retry(line);
    while (frame.tick < motion->tick && !frame.terminal()) step(ride, retry);
    if (frame.tick != motion->tick || !frame.released || frame.phase != RacePhase::running ||
        frame.position != motion->position || frame.velocity != motion->velocity || frame.elapsed != motion->elapsed)
        throw std::runtime_error("Practice did not resume the same movement after restarting");

    return {{"status", "PASS"}, {"edition", game_edition(game)}, {"course", course}, {"mode", "practice"},
            {"menu_sequence", menu}, {"launch_event", event}, {"player", player}, {"board", board}, {"weather", weather},
            {"steering_reference", guide}, {"release_tick", released}, {"finish_tick", finish},
            {"gate_ticks", crossing_ticks}, {"splits", splits}, {"judged_score", false}, {"records_allowed", false},
            {"ghost_awarded", false}, {"restart_movement_tick", frame.tick}};
} catch (const std::runtime_error& error) {
    constexpr std::string_view missing = "Missing game file: ";
    const std::string_view message(error.what());
    if (!message.starts_with(missing)) throw;
    return {{"status", "BLOCKED"}, {"course", course}, {"reason", "Practice input is unavailable"},
            {"missing", message.substr(missing.size())}};
}
} // namespace boarder
