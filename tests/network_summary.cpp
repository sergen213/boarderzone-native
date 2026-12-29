#include "network_summary.hpp"
#include <nlohmann/json.hpp>
#include <stdexcept>

int main() {
    using namespace boarder;
    using nlohmann::json;
    using Rows = std::vector<std::vector<std::string>>;
    const MenuStrings strings{{"TEXT_ID_POS", "Pos"}, {"TEXT_ID_NAME", "Name"}, {"TEXT_ID_TIME", "Time"},
                              {"TEXT_ID_POINTS", "Points"}, {"TEXT_ID_TOTAL", "total"}, {"TEXT_ID_RACE", "Race"},
                              {"ID_MULTIPLAYER_NETWORK_RACE_RESULTS", "Results"},
                              {"ID_MULTIPLAYER_NETWORK_RACE_TOTAL_RESULTS", "Total Results"}};
    const std::string local = "André-123456789012ÿ";
    const std::string latin = "Andr\xe9-123456789012\xff";
    const auto finish = [](unsigned lane, const std::string& name, unsigned place, unsigned points, float elapsed) {
        return json{{"lane", lane}, {"name", name}, {"place", place}, {"points", points},
                    {"elapsed", elapsed}, {"seconds", elapsed}, {"status", "finished"}, {"disconnected", false}};
    };
    const auto dnf = [](unsigned lane, const std::string& name, bool disconnected) {
        return json{{"lane", lane}, {"name", name}, {"place", nullptr}, {"points", 0}, {"status", "dnf"},
                    {"disconnected", disconnected}};
    };
    auto first = json::array({finish(0, "Zed", 1, 10, 91.5), finish(1, local, 2, 6, 91.5),
                              dnf(2, "Kay", false), dnf(3, "Lee", false)});
    auto last = json::array({finish(1, local, 1, 10, 4.029997348785f), finish(0, "Zed", 2, 6, 112.38f),
                             dnf(2, "Kay", true), dnf(3, "Lee", false)});
    // After 403 timed updates the raw clock displays ,02. Passing the
    // separately normalized score through the formatter would display ,01.
    last[0]["seconds"] = 4.02f;
    last[1]["disconnected"] = true; // The finish was recorded before the disconnect.
    json report{{"aborted", false}, {"rounds", json::array({{{"confirmed", true}, {"field", {{"riders", first}}}},
                                                           {{"confirmed", true}, {"field", {{"riders", last}}}}})},
                {"standings", json::array({{{"lane", 0}, {"name", "Zed"}, {"points", 16}},
                                            {{"lane", 1}, {"name", local}, {"points", 16}},
                                            {{"lane", 2}, {"name", "Kay"}, {"points", 0}},
                                            {{"lane", 3}, {"name", "Lee"}, {"points", 0}}})}};
    const NetworkStandings total(strings, report, 1);
    if (total.human_row != 2 || total.rows != Rows{{"Name", "Time", "Points", "total"},
                                                    {"Zed", "01:52,37 (DC)", "6", "16"},
                                                    {latin, "00:04,02", "10", "16"},
                                                    {"Kay", "Disconnected", "0", "0"}, {"Lee", "DNF", "0", "0"}})
        throw std::logic_error("Total standings lost a tied lane, finish, disconnect or full local name");
    const NetworkStandings opening(strings, report, 1, 0), closing(strings, report, 1, 1);
    if (opening.human_row != 2 || closing.human_row != 1 || opening.subtitle == closing.subtitle ||
        opening.rows[2] != Rows::value_type{"2", latin, "01:31,50", "6"} ||
        closing.rows[1] != Rows::value_type{"1", latin, "00:04,02", "10"} ||
        closing.rows[3] != Rows::value_type{"-", "Kay", "Disconnected", "0"})
        throw std::logic_error("Round review lost independent race order or local rider");

    auto reversed_leaders = report;
    reversed_leaders["rounds"][0]["field"]["riders"][1]["name"] = "zed";
    auto winner = finish(2, "Kay", 1, 10, 59.999996f);
    winner["disconnected"] = true;
    reversed_leaders["rounds"][1]["field"]["riders"] =
        json::array({winner, finish(0, "Zed", 2, 6, 60.), dnf(1, "zed", true), dnf(3, "Lee", false)});
    reversed_leaders["standings"] = json::array({{{"lane", 0}, {"name", "Zed"}, {"points", 16}},
                                                {{"lane", 2}, {"name", "Kay"}, {"points", 10}},
                                                {{"lane", 1}, {"name", "zed"}, {"points", 6}},
                                                {{"lane", 3}, {"name", "Lee"}, {"points", 0}}});
    const NetworkStandings winners_total(strings, reversed_leaders, 0), winners_round(strings, reversed_leaders, 0, 1);
    if (winners_total.human_row != 1 || winners_round.human_row != 2 ||
        winners_total.rows[1] != Rows::value_type{"Zed", "01:00,00", "6", "16"} ||
        winners_total.rows[2] != Rows::value_type{"Kay", "00:59,99 (DC)", "10", "10"} ||
        winners_total.rows[3] != Rows::value_type{"zed", "Disconnected", "0", "6"} ||
        winners_round.rows[1] != Rows::value_type{"1", "Kay", "00:59,99 (DC)", "10"})
        throw std::logic_error("Round and total results must preserve the local highlight and disconnected winner");

    auto live_departures = reversed_leaders;
    live_departures["room_round"] = 2;
    live_departures["rounds"].erase(live_departures["rounds"].begin());
    live_departures["standings"].back()["points"] = 4;
    live_departures["standings"].push_back({{"lane", 4}, {"name", "Absent"}, {"points", 3}});
    const NetworkStandings surviving_total(strings, live_departures, 0), surviving_round(strings, live_departures, 0, 0);
    if (surviving_total.human_row != 1 || surviving_round.human_row != 1 ||
        surviving_total.rows != Rows{{"Name", "Time", "Points", "total"},
                                     {"Zed", "01:00,00", "6", "16"}, {"Lee", "DNF", "0", "4"}} ||
        surviving_round.rows != Rows{{"Pos", "Name", "Time", "Points"},
                                     {"1", "Zed", "01:00,00", "6"}, {"-", "Lee", "DNF", "0"}})
        throw std::logic_error("Live results lost a DNF, kept an absent rider, or failed to compact the displayed places");
    live_departures.erase("room_round");
    const NetworkStandings archived_departures(strings, live_departures, 0);
    if (archived_departures.rows.back() != Rows::value_type{"Absent", "-", "-", "3"})
        throw std::logic_error("An absent historical participant lost their cumulative score or acquired a round result");

    // A live summary has just the latest confirmed round but keeps the
    // points earned in preceding rounds in its separate total column.
    const auto live_summary = [&](const json& riders, unsigned round, unsigned zed_points, unsigned local_points) {
        const json single{{"room_round", round},
                          {"rounds", json::array({{{"confirmed", true}, {"field", {{"riders", riders}}}}})},
                          {"standings", json::array({{{"lane", 0}, {"name", "Zed"}, {"points", zed_points}},
                                                     {{"lane", 1}, {"name", local}, {"points", local_points}}})}};
        return NetworkStandings(strings, single, 1);
    };
    const auto first_live = live_summary(json::array({first[0], first[1]}), 1, 10, 6);
    auto connected_zed = last[1];
    connected_zed["disconnected"] = false;
    const auto second_live = live_summary(json::array({last[0], connected_zed}), 2, 16, 16);
    if (first_live.subtitle != "Total Results - Race 1" || second_live.subtitle != "Total Results - Race 2")
        throw std::logic_error("Live results did not show the room's actual round number");
    if (first_live.human_row != 2 || second_live.human_row != 2 ||
        first_live.rows != Rows{{"Name", "Time", "Points", "total"},
                                {"Zed", "01:31,50", "10", "10"}, {latin, "01:31,50", "6", "6"}} ||
        second_live.rows != Rows{{"Name", "Time", "Points", "total"},
                                 {"Zed", "01:52,37", "6", "16"}, {latin, "00:04,02", "10", "16"}})
        throw std::logic_error("Live room results confused the current round awards with cumulative totals");
}
