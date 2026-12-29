#include "network_game.hpp"
#include <algorithm>
#include <array>
#include <nlohmann/json.hpp>
#include <set>

namespace boarder {
namespace {
fs::path round_path(const fs::path& base, unsigned round) {
    if (base.empty() || round == 1) return base;
    return base.parent_path() / (base.stem().string() + "-" + std::to_string(round) + base.extension().string());
}
} // namespace

nlohmann::json run_network_game(const Installation& game, NetworkSession& session, ViewOptions options) {
    using nlohmann::json;
    const auto& lobby = session.lobby();
    const auto& rider = lobby.seats.at(lobby.local_lane).rider;
    options.course = lobby.rules.course;
    options.weather = lobby.rules.weather;
    options.player = rider.player;
    options.board = rider.board;
    options.goofy = rider.goofy;
    options.player_name = rider.name;
    options.hud = true;
    const auto log = options.record_ride;
    const auto trace = options.record_network;
    const auto capture = options.capture;
    const bool live_room = lobby.revision != 0;
    const auto round_count = live_room ? 1u : lobby.rules.rounds;
    const auto previous_rounds = live_room ? lobby.completed_rounds : 0;
    // A guest learns the number of rounds only after joining. Catch a
    // second-round name collision before either rider starts the first.
    if (!trace.empty()) {
        std::set<fs::path> paths;
        for (unsigned round = 1; round <= round_count; ++round) {
            for (const auto* base : {&trace, &log, &capture}) {
                if (base->empty()) continue;
                const auto path = round_path(*base, previous_rounds + round);
                if (fs::exists(fs::symlink_status(path)) ||
                    !paths.insert(fs::weakly_canonical(fs::absolute(path))).second)
                    throw std::runtime_error("Choose distinct new files for every race output: " + path.string());
            }
        }
    }
    std::array<unsigned, max_race_players> points{};
    if (live_room)
        for (unsigned lane = 0; lane < lobby.seats.size(); ++lane)
            points[lane] = lobby.seats[lane].points;
    auto rounds = json::array();
    bool aborted = false;
    for (unsigned round = 1; round <= round_count; ++round) {
        options.record_ride = round_path(log, previous_rounds + round);
        options.record_network = round_path(trace, previous_rounds + round);
        options.capture = round_path(capture, previous_rounds + round);
        auto& report = rounds.emplace_back(play_course(game, options, nullptr, &session));
        if (!report.at("confirmed").get<bool>()) {
            aborted = true;
            break;
        }
        for (const auto& row : report.at("field").at("riders"))
            points.at(row.at("lane").get<unsigned>()) += row.at("points").get<unsigned>();
        if (!session.has_opponent()) break;
    }
    auto standings = json::array();
    for (unsigned lane = 0; lane < lobby.seats.size(); ++lane)
        standings.push_back({{"name", lobby.seats[lane].rider.name}, {"lane", lane}, {"points", points[lane]}});
    std::stable_sort(standings.begin(), standings.end(), [](const json& a, const json& b) {
        return a.at("points") > b.at("points");
    });
    json result{{"protocol", race_protocol}, {"course", options.course}, {"weather", options.weather},
                {"local_lane", lobby.local_lane}, {"aborted", aborted}};
    result["rounds"] = std::move(rounds);
    result["standings"] = std::move(standings);
    // The room can now replace or compact seats. The report above still
    // belongs to the confirmed starting roster and its lane numbers.
    if (live_room && !aborted) {
        result["room_round"] = previous_rounds + 1;
        session.return_to_lobby(points);
    }
    return result;
}
} // namespace boarder
