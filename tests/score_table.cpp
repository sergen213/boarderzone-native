#include "installation.hpp"
#include "score_table.hpp"
#include "time_attack.hpp"
#include "trajectory.hpp"
#include "workspace.hpp"

#include <fstream>
#include <iostream>
#include <limits>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace {
using namespace boarder;
using nlohmann::json;

void reject(auto operation) {
    try {
        operation();
    } catch (const std::runtime_error&) {
        return;
    }
    throw std::logic_error("Accepted an invalid score table");
}

void trick_top_placements() {
    // The same name and score may occur on many distinct historical nodes.
    // The last available display place belongs to the new entry, not to
    // the first namesake, and one additional old tie puts it off the list.
    std::vector<TrickRow> scores(99, {"Rider", "Night", "", {4, 3, 2, 1}});
    auto place = trick_score_place(scores, 10.f);
    const auto last = record_top_window(scores.size() + 1, place, 12);
    if (place != 100 || last.first != 88 || last.end != 100 || last.selected != 11)
        throw std::logic_error("Last Top score lost its insertion identity on a tie");
    scores.push_back(scores.front());
    place = trick_score_place(scores, 10.f);
    const auto off = record_top_window(scores.size() + 1, place, 12);
    if (place != 101 || off.first != 0 || off.end != 12 || off.selected != off.end - off.first)
        throw std::logic_error("Off-list score shifted or highlighted the Top window");
}

void timed_top_placements() {
    constexpr TimeAttackRecord tie{{1.f, 2.f, 10.f}, false};
    std::vector<TimeAttackRecord> times;
    times.reserve(100);
    times.resize(98, tie);
    times[1].has_replay = times[4].has_replay = true;

    const auto check = [&](unsigned rank, std::size_t first, std::size_t end, std::size_t selected) {
        constexpr std::size_t visible = 12;
        const auto place = time_attack_placement(times, 10.f);
        if (place.position != rank || place.replay_slot != 2)
            throw std::logic_error("Timed finish rank did not count all earlier rows independently of ghost slots");
        const auto preview = record_top_window(times.size() + 1, place.position, visible);
        if (preview.first != first || preview.end != end || preview.selected != selected)
            throw std::logic_error("Incorrect timed replay result window at rank " + std::to_string(rank));
        // A posted finish is already counted, unlike the preview.
        times.push_back(tie);
        const auto posted = record_top_window(times.size(), place.position, visible);
        times.pop_back();
        if (posted.first != first || posted.end != end || posted.selected != selected)
            throw std::logic_error("Incorrect posted timed replay result window at rank " + std::to_string(rank));
    };

    check(99, 87, 99, 11);
    times.push_back(tie);
    check(100, 88, 100, 11);
    times.push_back(tie);
    // The 101st result may still qualify for a ghost. It must not move the
    // standings viewport, tint another row or supply the result caption.
    check(101, 0, 12, 12);
    times.pop_back();
    check(100, 88, 100, 11);
}

void synthetic(const fs::path& root) {
    // Village Easy, observed US Time Attack choices. The two decimals
    // either side of a centisecond must survive loading as binary32.
    if (standings_clock(108.65f) != "01:48,65" || standings_clock(112.38f) != "01:52,37" ||
        standings_clock(131.03f) != "02:11,02" || standings_clock(60.f) != "01:00,00")
        throw std::logic_error("Standings clock rounded the stored timer");
    // Both editions pass the truncated grade through an integer before
    // formatting; a small negative rounds toward zero, not to a signed "-0".
    if (standings_points(-.005f) != "0" || standings_points(-0.f) != "0" ||
        standings_points(-.019f) != "-0.01" || standings_points(.019f) != "0.01")
        throw std::logic_error("Standings grades did not truncate through integer zero");
    const auto times = root / "Hill_HIGH_TIMES.txt";
    const auto scores = root / "Pipe_High_Scores.TXT";
    const std::string clocks = "{\r\n\t\"R\xe9,\\\\X\",1.23,25,87.2,\"\",\"\",0,\r\n"
                               "\t\"Y\",2,3,4,\"D\xed" "a\",\"2000/1/5\",1 \r\n}\r\n";
    std::ofstream(times, std::ios::binary) << clocks;
    auto rows = read_times(times);
    if (rows.size() != 2 || rows[0].rider != "Ré,\\X" || rows[0].has_replay || !rows[1].has_replay ||
        rows[1].light != "Día" || rows[0].times != std::array{1.23f, 25.f, 87.2f} || encode_times(rows) != clocks)
        throw std::logic_error("Clock order, Latin-1 text or replay flags lost");
    const auto report = inspect_scores(times);
    const auto& first = report.at("records").at(0);
    if (report.at("format") != "High times" || !first.at("flag").is_number_integer() ||
        first != json{{"rider", "Ré,\\X"}, {"times", {1.23, 25, 87.2}}, {"light", ""}, {"date", ""}, {"flag", 0}})
        throw std::logic_error("Clock inspector changed decimal precision or schema");

    const std::string grades = "{\r\n\t\"A\",1,3,2,4.125,\"Sun\",\"2000/0/5\" \r\n}\r\n";
    std::ofstream(scores, std::ios::binary) << grades;
    auto tricks = read_scores(scores);
    if (tricks.size() != 1 || tricks[0].components != std::array{1.f, 2.f, 3.f, 4.125f} ||
        tricks[0].total() != 10.125f || encode_scores(tricks) != grades)
        throw std::logic_error("Judge columns confused with native component order");
    const auto inspected = inspect_scores(scores);
    if (inspected.at("format") != "High scores" || inspected.at("records").at(0) !=
        json{{"rider", "A"}, {"light", "Sun"}, {"date", "2000/0/5"}, {"components", {1, 2, 3, 4.125}}, {"total", 10.125}})
        throw std::logic_error("Incorrect trick score inspection");
    tricks[0].components = {1.f, 0x1p-24f, 0x1p-24f, 0.f};
    if (tricks[0].total() != 1.f + 0x1p-23f) throw std::logic_error("Judge sum rounded before final store");
    tricks[0].components = {1.234567f, 0.f, 0.f, 0.f};
    if (encode_scores(tricks).find(",1.23457,0,0,0,") == std::string::npos)
        throw std::logic_error("Expected six significant digits");
    tricks[0].components = {.1953125f, .000012345678f, .2109375f, 1e7f};
    if (!encode_scores(tricks).contains(",0.195313,0.210938,1.23457e-005,1e+007,"))
        throw std::logic_error("Lost Windows score rounding or exponent digits");
    auto split = rows;
    split.front().times = {1.015625f, 2.03125f, 3.046875f};
    if (!encode_times(split).contains(",1.01563,2.03125,3.04688,"))
        throw std::logic_error("Windows split time rounded a decimal midpoint to even");
    tricks[0].components[0] = std::numeric_limits<float>::infinity();
    reject([&] { encode_scores(tricks); });
    // Cancellation exposes the two x87 accumulation orders. Only the
    // components are stored; a reload recomputes the total in reverse.
    const std::array live{TrickRow{"A", "Day", "", {1e37f, 3.f, -1e37f, 4.f}}};
    std::ofstream(scores, std::ios::binary) << encode_scores(live);
    const auto saved = read_scores(scores);
    if (live.front().total() != 7.f || saved.size() != 1 || saved.front().components != live.front().components ||
        saved.front().total() != 0.f || inspect_scores(scores).at("records").at(0).at("total") != 0.f)
        throw std::logic_error("Live and reloaded grades used the same sum order");
    std::ofstream(scores) << R"({"R\xE9 \"The \\Rider\",}",0,0,0,0,"\116ight","2000/0/5"})";
    const auto quoted = read_scores(scores);
    if (quoted.size() != 1 || quoted[0].rider != "Ré \"The \\Rider\",}" || quoted[0].light != "Night" ||
        quoted[0].date != "2000/0/5" || quoted[0].total() != 0.f)
        throw std::logic_error("Original literal escapes changed the rider, daytime, date or zero grade");
    std::ofstream(scores) << encode_scores(quoted);
    if (read_scores(scores).at(0).rider != quoted[0].rider ||
        inspect_scores(scores).at("records").at(0).at("rider") != quoted[0].rider)
        throw std::logic_error("Quoted name did not survive a score-table save");
    rows[0].rider = "漢";
    reject([&] { encode_times(rows); });
    reject([&] { read_scores(times); });
    reject([&] { read_times(scores); });
    std::ofstream(times) << "{\"A\",1,2,3,\"\",\"\",2,\"B\",1,2,4,\"\",\"\",-1}";
    const auto flagged = read_times(times);
    const auto inspected_flags = inspect_scores(times).at("records");
    if (flagged.size() != 2 || !flagged[0].has_replay || !flagged[1].has_replay ||
        inspected_flags.at(0).at("flag") != 1 || inspected_flags.at(1).at("flag") != 1 ||
        encode_times(flagged) != "{\r\n\t\"A\",1,2,3,\"\",\"\",1,\r\n\t\"B\",1,2,4,\"\",\"\",1 \r\n}\r\n")
        throw std::logic_error("Nonzero integer replay flags were not normalized");
    std::ofstream(times) << "{\"A\",1,2,3,\"\",\"2000/1/1\", \n \"0\",1,2,4,\"Night\",\"\"}";
    const auto legacy = read_times(times);
    const auto legacy_report = inspect_scores(times).at("records");
    if (legacy.size() != 2 || !legacy[0].has_replay || !legacy[1].has_replay || legacy[1].rider != "0" ||
        legacy_report.at(0).at("flag") != 1 || legacy_report.at(1).at("flag") != 1 ||
        encode_times(legacy) != "{\r\n\t\"A\",1,2,3,\"\",\"2000/1/1\",1,\r\n\t\"0\",1,2,4,\"Night\",\"\",1 \r\n}\r\n")
        throw std::logic_error("Legacy high times did not acquire replay flags on conversion");
    for (auto invalid : {"{\"A\",1,2,3,\"\",\"\",0.5}", "{\"A\",1,2,3,\"\",\"\",2147483648}",
                         "{\"A\",1,2,3,\"\",\"\",-2147483649}", "{\"A\",1,2,3,\"\",\"\",true}",
                         "{\"A\",1,2,3,\"\",\"\",0,\"B\",1,2,4,\"\",\"\"}",
                         "{\"A\",1,2,3,\"\",\"\",\"B\",1,2,4,\"\",\"\",0}",
                         "{\"A\",1,2,3,\"\",\"\",}", "{\"A\",1,2,3,\"\",\"\",\"1\"}",
                         "{\"A\",1,2,3,\"\",\"\",0,", "{\"A\",1,2,3,\"\",\"\",0,}",
                         "{\"A\",1,2,1e99,\"\",\"\",0}", "{}junk"}) {
        std::ofstream(times) << invalid;
        reject([&] { read_times(times); });
    }
}
} // namespace

int main(int argc, char** argv) try {
    Workspace fixture(fs::temp_directory_path() / "boarder-score-table");
    synthetic(fixture.root);
    trick_top_placements();
    timed_top_placements();
    for (int i = 1; i < argc; ++i) {
        const Installation game(argv[i]);
        for (const auto& [key, file] : game.files()) {
            if (!key.ends_with("_high_times.txt") && !key.ends_with("_high_scores.txt")) continue;
            const auto copy = fixture.root / file.filename();
            std::ofstream(copy, std::ios::binary) << (key.ends_with("_high_times.txt") ?
                encode_times(read_times(file)) : encode_scores(read_scores(file)));
            if (inspect_scores(copy) != inspect_scores(file)) throw std::logic_error("Installed records changed on save");
        }
    }
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
