#include "ride_schedules.hpp"

#include "diagnostic_pilot.hpp"
#include "installation.hpp"
#include "ride_script.hpp"
#include "trajectory.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace boarder::schedules {
nlohmann::json route(const Installation& game, const fs::path& reference_actions) {
    using nlohmann::json;
    constexpr auto weather = "night";
    constexpr unsigned archived_dispatches = 18'953;
    const bool archived = !reference_actions.empty();
    const unsigned runout = archived ? 305 : 10;
    LiveRide ride(game, easy, akiko, board, weather);

    const auto run = [&](Control control) {
        LiveFrame crossing;
        json finish;
        unsigned dispatches = 0;
        const auto result = compare(archived ? "Village Easy US keyboard archive" : "Village Easy pilot",
                                    ride, archived ? archived_dispatches : 22'000, std::move(control),
                                    [&](unsigned dispatch, const LiveRide& current) {
            dispatches = dispatch + 1;
            const auto& frame = current.frame();
            if (finish.is_null()) {
                if (!frame.terminal()) return;
                const auto& splits = frame.results;
                if (frame.phase != RacePhase::finished || !frame.released || frame.checkpoints != 2 ||
                    !(splits[0] > 0 && splits[0] < splits[1] && splits[1] < splits[2]) ||
                    splits[2] != frame.elapsed || frame.tick != dispatches)
                    throw std::runtime_error("Village Easy did not finish with two ordered splits and a stopped clock");
                crossing = frame;
                finish = current.report();
                return;
            }
            if (frame.tick != crossing.tick || frame.phase != crossing.phase ||
                frame.elapsed != crossing.elapsed || frame.results != crossing.results)
                throw std::runtime_error("Village Easy runout changed the finished race clock or result");
            if (dispatch == crossing.tick && frame.position == crossing.position)
                throw std::runtime_error("Village Easy rider did not move on the first runout dispatch");
        }, runout);

        if (finish.is_null() || dispatches != crossing.tick + runout)
            throw std::runtime_error("Village Easy did not complete the course and all runout dispatches");
        const auto gates = finish.at("gate_ticks").get<std::array<int, 4>>();
        if (!(gates[0] >= 0 && gates[0] < gates[1] && gates[1] < gates[2] && gates[2] < gates[3]) ||
            gates[3] != int(crossing.tick) - 1)
            throw std::runtime_error("Village Easy gate events were missing, out of order or late");
        for (const auto* field : {"gate_ticks", "score_centiseconds", "movement", "physics_steps"})
            if (result.at(field) != finish.at(field))
                throw std::runtime_error(std::string("Village Easy runout changed ") + field);
        const auto& movement = finish.at("movement");
        const auto distance = movement.at("distance_3d").get<double>();
        if (!std::isfinite(distance) || distance <= 0)
            throw std::runtime_error("Village Easy did not measure the ridden distance");
        if (archived && (dispatches != archived_dispatches || crossing.tick != 18'648 ||
                         gates != std::array{399, 3325, 14089, 18647} ||
                         crossing.results != std::array{29.2505741f, 136.894043f, 182.459f} ||
                         finish.at("score_centiseconds") != json::array({2926, 13690, 18245}) ||
                         finish.at("physics_steps") != 18'347))
            throw std::runtime_error("Village Easy keyboard archive no longer reproduces the observed finish");

        return json{{"input", archived ? "archived_us_keyboard" : "diagnostic_pilot"},
                    {"dispatches", dispatches}, {"finish_tick", crossing.tick},
                    {"gate_ticks", gates}, {"splits_seconds", crossing.results},
                    {"score_centiseconds", finish.at("score_centiseconds")},
                    {"physics_steps", finish.at("physics_steps")}, {"runout_dispatches", runout},
                    {"finish_position", finish.at("position")}, {"runout_position", result.at("position")},
                    {"manual_recoveries", finish.at("manual_recoveries")},
                    {"auto_recoveries", finish.at("auto_recoveries")}, {"movement", movement}};
    };

    if (archived) {
        const auto edition = game_edition(game);
        if (edition != "Boarder Zone") throw std::runtime_error("Village Easy keyboard archive is US-only");
        const auto actions = read_ride_script(reference_actions, {edition, easy, akiko, board, weather});
        if (std::ranges::any_of(actions, [](const RideCommand& command) {
                return command.tick >= archived_dispatches || command.recover || command.keys.stick || command.keys.mouse;
            }))
            throw std::runtime_error("Village Easy archive must contain only the observed keyboard actions");
        RideScriptCursor cursor(actions);
        // The race clock freezes at the finish, but original input polls continue.
        return run([&](unsigned dispatch, const LiveRide&) {
            Command command;
            cursor.apply(dispatch, command.actions, command.recover);
            return command;
        });
    }

    const auto line = read_trajectory(game.require(course_content_directory(easy) + "replays/replay_0.dat"));
    DiagnosticPilot pilot(line);
    return run([&](unsigned dispatch, const LiveRide& current) {
        if (current.frame().terminal()) return Command{};
        const auto input = pilot.steer(dispatch, current.frame());
        return Command{input.keys, input.recover};
    });
}
} // namespace boarder::schedules
