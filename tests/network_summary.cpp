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
    const auto finish = [](unsigned lane, const std::string& name, unsigned place, unsigned points, double seconds) {
        return json{{"lane", lane}, {"name", name}, {"place", place}, {"points", points}, {"seconds", seconds},
                    {"status", "finished"}, {"disconnected", false}};
    };
    const auto dnf = [](unsigned lane, const std::string& name, bool disconnected) {
        return json{{"lane", lane}, {"name", name}, {"place", nullptr}, {"points", 0}, {"status", "dnf"},
                    {"disconnected", disconnected}};
    };
    auto first = json::array({finish(0, "Zed", 1, 10, 91.5), finish(1, local, 2, 6, 91.5),
                              dnf(2, "Kay", false), dnf(3, "Lee", false)});
    auto last = json::array({finish(1, local, 1, 10, 93.25), finish(0, "Zed", 2, 6, 112.38),
                             dnf(2, "Kay", true), dnf(3, "Lee", false)});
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
                                                    {latin, "01:33,25", "10", "16"},
                                                    {"Kay", "Disconnected", "0", "0"}, {"Lee", "DNF", "0", "0"}})
        throw std::logic_error("Total standings lost a tied lane, finish, disconnect or full local name");
    const NetworkStandings opening(strings, report, 1, 0), closing(strings, report, 1, 1);
    if (opening.human_row != 2 || closing.human_row != 1 || opening.subtitle == closing.subtitle ||
        opening.rows[2] != Rows::value_type{"2", latin, "01:31,50", "6"} ||
        closing.rows[1] != Rows::value_type{"1", latin, "01:33,25", "10"} ||
        closing.rows[3] != Rows::value_type{"-", "Kay", "Disconnected", "0"})
        throw std::logic_error("Round review lost independent race order or local rider");

    report["aborted"] = true;
    auto& stopped = report["rounds"][1];
    stopped["confirmed"] = false;
    stopped["field"]["riders"][3]["status"] = "active";
    report["standings"][0]["points"] = 10;
    report["standings"][1]["points"] = 6;
    const NetworkStandings partial(strings, report, 1), aborted(strings, report, 1, 1);
    if (!partial.subtitle.contains("Aborted") || !aborted.subtitle.contains("Aborted") ||
        partial.rows[2] != Rows::value_type{latin, "01:33,25", "-", "6"} || aborted.rows[1][3] != "-" ||
        aborted.rows[4][2] == "DNF" || NetworkStandings(strings, report, 1, 0).rows != opening.rows)
        throw std::logic_error("Unconfirmed race changed awards or marked a still-active rider DNF");
}
