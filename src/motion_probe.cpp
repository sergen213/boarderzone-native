#include "motion_probe.hpp"
#include "motion_trace.hpp"
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace boarder {
namespace {
using nlohmann::json;
constexpr auto village = "data/levels/village/tracks/easy/resource_config.txt";
constexpr auto akiko = "data/characters/akiko/plrcnf.txt";
constexpr auto stylus = "data/boards/board_1/boardcnf.txt";

std::string first_difference(const json& proof) {
    unsigned first_line = 0;
    std::string field;
    const auto note = [&](const json& checks, std::string_view scope) {
        for (auto check = checks.begin(); check != checks.end(); ++check) {
            if (!check->is_object()) continue;
            const auto line = check->find("first_error_line");
            if (line == check->end() || (first_line && *line >= first_line)) continue;
            first_line = line->get<unsigned>();
            field = scope;
            field += check.key();
        }
    };
    note(proof.at("keyboard"), "keyboard ");
    note(proof.at("keyboard_only"), "keyboard-only ");
    note(proof.at("static_meshes"), "scenery ");
    note(proof, "observed-operation ");
    if (first_line) return "; " + field + " first differed at line " + std::to_string(first_line);
    if (proof.at("missing_overlap") == true) return "; missing recorded overlap decisions";
    return {};
}
} // namespace

json check_motion_reference(const Installation& game, const fs::path& trace, std::string_view revision) {
    const auto edition = game_edition(game);
    if (edition != "Boarder Zone" || revision != "US RIP data")
        return {{"status", "BLOCKED"}, {"reason", "The Windows motion reference requires US Boarder Zone RIP data"},
                {"edition", edition}, {"installation_version", revision}};
    if (!fs::exists(trace))
        return {{"status", "BLOCKED"}, {"reason", "Archived Windows motion trace not found"}, {"missing", trace.string()}};

    try {
        const auto proof = verify_ride(game, village, akiko, stylus, "night", trace, false);
        const auto& keyboard = proof.at("keyboard_only");
        const auto sequence_error_line = keyboard.at("sequence_error_line").get<unsigned>();
        if (sequence_error_line)
            throw std::runtime_error("Motion observations do not pair with active keyboard polls at trace line " +
                                     std::to_string(sequence_error_line));
        const auto ticks = proof.at("ticks").get<unsigned>();
        const auto prefix = keyboard.at("exact_motion_prefix").get<unsigned>();
        const auto& status = proof.at("status").get_ref<const std::string&>();
        if (status != "PASS" || keyboard.at("ticks") != ticks || prefix != ticks)
            throw std::runtime_error("Ride verification " + status + ": exact keyboard-only motion " +
                                     std::to_string(prefix) + '/' + std::to_string(ticks) + " observed ticks" +
                                     first_difference(proof));

        const auto finish = keyboard.at("finish_observation").get<unsigned>();
        const auto& final = keyboard.at("final");
        if (!finish)
            throw std::runtime_error("No complete full-course finish in " + std::to_string(ticks) +
                                     " exact motion observations (native phase: " +
                                     final.at("phase").get_ref<const std::string&>() + ')');
        return {{"status", "PASS"}, {"course", village}, {"player", akiko}, {"board", stylus},
                {"weather", "night"}, {"goofy", false}, {"keyboard_polls", proof.at("keyboard").at("polls")},
                {"observed_ticks", ticks}, {"exact_motion_prefix", prefix}, {"finish_observation", finish},
                {"observed_runout_ticks", ticks - finish}, {"native_finish_tick", final.at("tick")},
                {"native_finish_seconds", final.at("elapsed")}, {"native_gate_ticks", final.at("gate_ticks")}};
    } catch (const json::exception& error) {
        throw std::runtime_error(std::string("Invalid motion trace: ") + error.what());
    } catch (const std::runtime_error& error) {
        constexpr std::string_view missing = "Missing game file: ";
        const std::string_view message = error.what();
        if (!message.starts_with(missing)) throw;
        return {{"status", "BLOCKED"}, {"reason", "Reference ride assets are unavailable"},
                {"missing", message.substr(missing.size())}};
    }
}
} // namespace boarder
