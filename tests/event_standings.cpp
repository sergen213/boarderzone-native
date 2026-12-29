#include "career.hpp"
#include "menu_results.hpp"
#include <nlohmann/json.hpp>
#include <stdexcept>

int main() {
    using namespace boarder;
    const MenuStrings strings{{"TEXT_ID_NAME", "Name"}, {"TEXT_ID_AMP", "amp"},
                              {"TEXT_ID_NON_ROT", "non-rot"}, {"TEXT_ID_ROT", "rot"},
                              {"TEXT_ID_TECH_MERITS", "tech"}, {"TEXT_ID_TOTAL", "total"}};
    // A tie retains the judge's ordering. 0.29f is below a hundredth boundary
    // after widening, and the zero-score rider still belongs in the table.
    const auto results = nlohmann::json::array({
        {{"place", 1}, {"name", "Zed"}, {"human", false}, {"components", {1.999, 2, 3, 4.125}}, {"score", 11.124}},
        {{"place", 2}, {"name", "Ana"}, {"human", true}, {"components", {2.5, 1.5, 4, 3.124}}, {"score", 11.124}},
        {{"place", 3}, {"name", "Ivy"}, {"human", false}, {"components", {0.29, 0, 0, 0}}, {"score", 0.29}},
        // Imported negative fractions truncate to integer zero, never "-0".
        {{"place", 4}, {"name", "Lee"}, {"human", false}, {"components", {-0.005, 0, 0, -0.0}}, {"score", -0.005}}});
    const EventStandings pipe(strings, Discipline::Halfpipe, results);
    using Rows = std::vector<std::vector<std::string>>;
    if (pipe.human_row != 2 || pipe.rows != Rows{{"Name", "amp", "non-rot", "rot", "tech", "total"},
                                                 {"Zed", "1.99", "2", "3", "4.12", "11.12"},
                                                 {"Ana", "2.5", "1.5", "4", "3.12", "11.12"},
                                                 {"Ivy", "0.28", "0", "0", "0", "0.28"},
                                                 {"Lee", "0", "0", "0", "0", "0"}})
        throw std::logic_error("Halfpipe lost its name-first order, rider identity or truncated judge scores");
    const EventStandings air(strings, Discipline::BigAir, results);
    if (air.human_row != 2 || air.rows != Rows{{"Name", "amp", "tech", "total"},
                                               {"Zed", "1.99", "4.12", "11.12"},
                                               {"Ana", "2.5", "3.12", "11.12"},
                                               {"Ivy", "0.28", "0", "0.28"},
                                               {"Lee", "0", "0", "0"}})
        throw std::logic_error("Air must skip rotation columns without rebuilding the stored total");

    const EventStandings empty(strings, Discipline::BigAir, nlohmann::json::array());
    if (empty.human_row != 0 || empty.rows != Rows{{"Name", "amp", "tech", "total"}})
        throw std::logic_error("An empty event must keep its headings without a rider row");
}
