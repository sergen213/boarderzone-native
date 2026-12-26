#include "network_game.hpp"
#include <algorithm>
#include <array>
#include <nlohmann/json.hpp>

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
    const auto capture = options.capture;
    std::array<unsigned, max_race_players> points{};
    auto rounds = json::array();
    bool aborted = false;
    for (unsigned round = 1; round <= lobby.rules.rounds; ++round) {
        options.record_ride = round_path(log, round);
        options.capture = round_path(capture, round);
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
    return result;
}
} // namespace boarder
