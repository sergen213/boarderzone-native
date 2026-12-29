#include "network_trace.hpp"
#include "network_field.hpp"
#include "roster_items.hpp"
#include "world_config.hpp"

#include <algorithm>
#include <map>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <utility>

namespace boarder {
namespace {
using nlohmann::json;

std::map<std::string, std::string> roster_configs(const Installation& game, std::string_view list,
                                                std::string_view kind, std::string_view field) {
    std::map<std::string, std::string> configs;
    for (const auto& entry : read_settings(game.require(list))) {
        if (entry.name != kind) continue;
        auto key = resource_key(text(entry.children, field));
        // As in NetworkSession, the first entry for each directory wins.
        configs.try_emplace(roster_item_id(key), std::move(key));
    }
    return configs;
}

void validate_installation(const Installation& game, const LobbyState& lobby) {
    if (lobby.rules.edition != game_edition(game))
        throw std::runtime_error("Network race edition mismatch");
    game.require(lobby.rules.course);
    const auto characters = roster_configs(game, "data/characters/player_types.txt", "player", "player_config_file");
    const auto boards = roster_configs(game, "data/boards/board_types.txt", "board", "board_config_file");
    for (const auto& seat : lobby.seats) {
        const auto& rider = seat.rider;
        const auto character = roster_item_id(rider.player);
        if (!std::ranges::contains(playable_riders, character))
            throw std::runtime_error("Select a playable network rider");
        const auto player = characters.find(character);
        if (player == characters.end() || player->second != rider.player)
            throw std::runtime_error("Character not in the network roster");
        const auto board = boards.find(roster_item_id(rider.board));
        if (board == boards.end() || board->second != rider.board)
            throw std::runtime_error("Board not in the network roster");
        game.require(rider.player);
        game.require(rider.board);
    }
}

json mismatch_at(unsigned tick, const char* reason, const auto& expected, const auto& actual) {
    return {{"tick", tick}, {"reason", reason}, {"expected", expected}, {"actual", actual}};
}
} // namespace

nlohmann::json verify_network_trace(const Installation& game, const fs::path& path) {
    NetworkTraceReader reader(path);
    const auto& lobby = reader.lobby();
    validate_installation(game, lobby);
    const auto& rules = lobby.rules;
    const auto& local = lobby.seats.at(lobby.local_lane).rider;
    LiveRide ride(game, rules.course, local.player, local.board, rules.weather, false, RaceDistance::Full, local.goofy);
    NetworkField field(game, lobby, ride);

    unsigned matched = 0;
    json mismatch;
    const auto initial = field.checksum();
    if (initial != reader.initial_checksum())
        mismatch = mismatch_at(0, "initial_checksum", reader.initial_checksum(), initial);
    while (const auto frame = reader.next()) {
        // Even after a simulation mismatch, validate the rest of the file's structure.
        if (!mismatch.is_null()) continue;
        if (field.finished()) {
            mismatch = mismatch_at(frame->field.tick + 1, "extra_tick", field.tick(), frame->field.tick + 1);
            continue;
        }
        // The field applies the committed disconnect mask and owns the simulation
        // observers. Display effects and presentation observers are not replay inputs.
        field.step(frame->field);
        const auto actual = field.checksum();
        if (actual != frame->checksum)
            mismatch = mismatch_at(field.tick(), "post_tick_checksum", frame->checksum, actual);
        else
            ++matched;
    }
    const bool confirmed = reader.confirmed();
    const bool finished = field.finished();
    if (mismatch.is_null() && confirmed && !finished)
        mismatch = mismatch_at(field.tick(), "premature_confirmation", true, false);

    json report{{"status", mismatch.is_null() ? (confirmed ? "PASS" : "PARTIAL") : "FAIL"},
                {"ticks", matched}, {"field", field.report()}, {"local_lane", lobby.local_lane},
                {"protocol", race_protocol}, {"course", rules.course}, {"weather", rules.weather},
                {"confirmed", confirmed}, {"finished", finished}};
    if (!mismatch.is_null()) report["first_mismatch"] = std::move(mismatch);
    return report;
}
} // namespace boarder
