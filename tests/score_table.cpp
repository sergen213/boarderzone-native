#include "installation.hpp"
#include "score_table.hpp"
#include "time_attack.hpp"
#include "trajectory.hpp"
#include "workspace.hpp"

#include <cmath>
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
    std::vector<TrickRow> scores(98, {"Rider", "Night", "", {4, 3, 2, 1}});
    const auto check = [&](std::size_t rank, std::size_t count, std::size_t selected) {
        const auto place = trick_score_place(scores, 10.f);
        const auto top = record_top(scores.size() + 1, place);
        if (place != rank || top.count != count || top.selected != selected)
            throw std::logic_error("Incorrect tied trick result at rank " + std::to_string(rank));
    };
    check(99, 99, 98);
    scores.push_back(scores.front());
    check(100, 100, 99);
    scores.push_back(scores.front());
    check(101, 100, 100);
}

void timed_top_placements() {
    constexpr TimeAttackRecord tie{{1.f, 2.f, 10.f}, false};
    std::vector<TimeAttackRecord> times;
    times.reserve(100);
    times.resize(98, tie);
    times[1].has_replay = times[4].has_replay = true;

    const auto check = [&](unsigned rank, std::size_t count, std::size_t selected) {
        const auto place = time_attack_placement(times, 10.f);
        if (place.position != rank || place.replay_slot != 2)
            throw std::logic_error("Timed finish rank did not count all earlier rows independently of ghost slots");
        const auto preview = record_top(times.size() + 1, place.position);
        if (preview.count != count || preview.selected != selected)
            throw std::logic_error("Incorrect timed replay result at rank " + std::to_string(rank));
        // A posted finish is already counted, unlike the preview.
        times.push_back(tie);
        const auto posted = record_top(times.size(), place.position);
        times.pop_back();
        if (posted.count != count || posted.selected != selected)
            throw std::logic_error("Incorrect posted timed replay result at rank " + std::to_string(rank));
    };

    check(99, 99, 98);
    times.push_back(tie);
    check(100, 100, 99);
    times.push_back(tie);
    // The 101st result may still qualify for a ghost, but must not tint another row.
    check(101, 100, 100);
    times.pop_back();
    check(100, 100, 99);
}

void hold_scroll_keys(ReplayResultsScroll& scroll, int ticks, bool up, bool down) {
    for (int i = 0; i < ticks; ++i) {
        scroll.poll(up, down);
        scroll.advance(1);
    }
}

bool near_value(float actual, float expected, float tolerance = .001f) {
    return std::abs(actual - expected) < tolerance;
}

void replay_result_rows() {
    // The heading counts toward the animation threshold and travels with the ranks.
    ReplayResultsScroll short_table(13, 15, 20.f);
    if (short_table.first() != 0 || short_table.end() != 13)
        throw std::logic_error("Short results failed to snap into view");
    for (std::size_t i = 0; i < short_table.end(); ++i)
        if (short_table.y(i) != 20.f * static_cast<float>(i) || short_table.alpha(i) != 1.f)
            throw std::logic_error("Short results displaced or faded a row");

    hold_scroll_keys(short_table, 15, false, true);
    if (short_table.y(0) != 0.f || short_table.end() != 13)
        throw std::logic_error("Held Down scrolled a snapped table");

    ReplayResultsScroll entering(14, 15, 20.f);
    entering.advance(1);
    if (entering.first() != 0 || entering.end() != 1 || !near_value(entering.y(0), 299.7f) ||
        !near_value(entering.alpha(0), .015f))
        throw std::logic_error("Animated heading did not enter from below");
    entering.advance(1000);
    if (entering.first() != 0 || entering.end() != 14 || entering.y(0) != 0.f || entering.alpha(13) != 1.f)
        throw std::logic_error("Animated short results did not settle at the heading");

    ReplayResultsScroll full(16, 15, 20.f);
    full.advance(1067);
    if (full.first() != 1 || full.end() != 16 || full.y(1) != 0.f || full.y(15) != 280.f)
        throw std::logic_error("First overflowing rank failed to displace the heading");

    ReplayResultsScroll scroll(20, 15, 20.f);
    scroll.advance(101);
    if (scroll.first() != 0 || scroll.end() != 2 || !near_value(scroll.y(0), 269.7f) ||
        scroll.alpha(0) != 1.f || !near_value(scroll.alpha(1), .515f))
        throw std::logic_error("First rank did not fade in behind the moving heading");
    scroll.advance(1000);
    if (scroll.first() != 1 || scroll.end() != 17 || !near_value(scroll.y(1), -10.3f, .002f) ||
        !near_value(scroll.y(16), 289.7f, .002f) || !near_value(scroll.alpha(1), .485f) ||
        scroll.alpha(2) != 1.f || !near_value(scroll.alpha(16), .515f))
        throw std::logic_error("Opposite edges of the scrolling standings did not fade together");
    scroll.advance(233);
    for (int i = 0; i < 10; ++i) {
        if (scroll.first() != 5 || scroll.end() != 20 || scroll.y(5) != 0.f || scroll.y(19) != 280.f ||
            scroll.alpha(5) != 1.f || scroll.alpha(19) != 1.f)
            throw std::logic_error("Standings overshot or drifted past the final rank");
        scroll.advance(1);
    }
    // The manual Down target is one row beyond the automatic resting position.
    scroll.poll(false, true);
    scroll.advance(62);
    if (scroll.first() != 6 || scroll.end() != 20 || scroll.y(6) != 0.f || scroll.y(19) != 260.f)
        throw std::logic_error("Released Down failed to reach its distinct manual target");
}

void replay_result_batches() {
    ReplayResultsScroll entry(20, 15, 20.f);
    entry.poll(false, true);
    entry.advance(0);
    if (entry.y(0) != 300.f || entry.alpha(0) != 0.f)
        throw std::logic_error("The transition dispatch counted as a visible menu cycle");
    entry.poll(false, false);
    entry.advance(1);
    if (!near_value(entry.y(0), 299.67f))
        throw std::logic_error("Release erased the transition Down poll");

    ReplayResultsScroll held(20, 15, 20.f);
    for (int i = 0; i < 3; ++i)
        held.poll(false, true);
    held.advance(2);
    if (!near_value(held.y(0), 299.2014f))
        throw std::logic_error("Paint did not use the final speed for both visible cycles");

    ReplayResultsScroll reversed(20, 15, 20.f);
    reversed.poll(true, false);
    reversed.poll(false, false);
    reversed.advance(40);
    if (reversed.y(0) != 300.f)
        throw std::logic_error("Released entry Up moved inside the reversal dead band");

    ReplayResultsScroll excess(20, 15, 20.f);
    excess.poll(false, true);
    excess.advance(100);
    if (excess.y(0) != 267.f)
        throw std::logic_error("Excess menu cycles polled Down again");
    excess.advance(std::numeric_limits<std::int64_t>::max());
    if (excess.first() != 6 || excess.y(6) != 0.f)
        throw std::logic_error("Long Paint failed to stop at the manual target");

    ReplayResultsScroll rounded(20, 15, 20.f);
    rounded.advance(999);
    if (rounded.y(0) != .300018310546875f)
        throw std::logic_error("Paint failed to round batch time before computing displacement");
}

void replay_result_controls() {
    ReplayResultsScroll scroll(20, 15, 20.f);
    scroll.advance(1101);
    const float before = scroll.y(1);
    scroll.poll(false, true);
    scroll.advance(1);
    if (!near_value(scroll.y(1), before - .33f))
        throw std::logic_error("Results did not accelerate before Paint");
    scroll.poll(false, false);
    scroll.advance(1);
    if (!near_value(scroll.y(1), before - .66f))
        throw std::logic_error("Results lost the accelerated Down speed on release");

    // Up then Down on every poll leaves a positive restart speed below the motion threshold.
    hold_scroll_keys(scroll, 15, true, true);
    const float stopped = scroll.y(1);
    if (!near_value(stopped, before - .66f))
        throw std::logic_error("Simultaneous scroll keys failed to stop the standings");
    hold_scroll_keys(scroll, 10, false, true);
    if (scroll.y(1) != stopped)
        throw std::logic_error("Simultaneous keys resumed downward scrolling too soon");
    hold_scroll_keys(scroll, 1, false, true);
    if (!near_value(scroll.y(1), stopped - .285312f))
        throw std::logic_error("Simultaneous keys did not leave Down as the last direction");

    const float reversing = scroll.y(1);
    hold_scroll_keys(scroll, 11, true, false);
    if (scroll.y(1) != reversing)
        throw std::logic_error("Reversed results moved before the speed threshold");
    hold_scroll_keys(scroll, 1, true, false);
    scroll.poll(false, false);
    scroll.advance(1);
    if (!near_value(scroll.y(1), reversing + .570623f))
        throw std::logic_error("Reversed standings did not keep moving toward the heading on release");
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
    replay_result_rows();
    replay_result_batches();
    replay_result_controls();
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
