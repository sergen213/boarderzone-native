#include "record_book.hpp"
#include "diagnostic_pilot.hpp"
#include "live_ride.hpp"
#include "race_field.hpp"
#include "review_recording.hpp"
#include "snapshot.hpp"
#include "trajectory.hpp"
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <nlohmann/json.hpp>

namespace {
using namespace boarder;
using nlohmann::json;
constexpr auto downhill = "data/levels/village/tracks/easy/resource_config.txt";
constexpr auto ramp = "data/levels/alpine/ramp/resource_config.txt";
constexpr auto table = "village_tracks_easy_high_times.txt";

void require(bool ok, const char* message) {
    if (!ok) throw std::logic_error(message);
}
void reject(auto work) {
    try { work(); }
    catch (const std::runtime_error&) { return; }
    throw std::logic_error("Invalid record publication or slot accepted");
}

void legacy_tables() {
    Workspace scratch(fs::temp_directory_path() / "legacy-record-book");
    std::string data = "{\"Late\",1,2,200,\"Day\",\"\",\"Invalid\",2,2,5,\"Day\",\"\","
                       "\"First\",1,2,9,\"Day\",\"\",\"Second\",1,2,9,\"Night\",\"\"";
    for (unsigned i = 10; i < 110; ++i)
        data += ",\"Next\",1,2," + std::to_string(i) + ",\"Night\",\"\"";
    data += '}';
    for (const auto edition : {"Boarder Zone", "Supreme Snowboarding"}) {
        const auto installed = scratch.root / edition;
        fs::create_directories((installed / downhill).parent_path());
        fs::create_directories(installed / "saved_data");
        write_new(installed / downhill, "");
        write_new(installed / "boarderzone-edition.txt", std::string(edition) + '\n');
        write_new(installed / "saved_data" / table, data);
        const Installation game(installed);
        const RecordBook book(game, downhill, scratch.root / "records");
        const auto rows = book.times();
        const auto clocks = book.clocks();
        require(rows.size() == 100 && rows.front().rider == "First" && rows[1].rider == "Second" &&
                rows.back().times[2] == 107 && time_attack_row(clocks, 99) == 99 &&
                !time_attack_placement(clocks, 12.f).replay_eligible(),
                "Legacy flags, invalid splits, tied order or load cap lost");
        require(!book.has_ghost(game, 0) && !fs::exists(scratch.root / "records"),
                "An old replay flag manufactured a recording or a private save");
    }
}

void tables() {
    Workspace scratch(fs::temp_directory_path() / "record-book");
    const auto installed = scratch.root / "installed", records = scratch.root / "records";
    const auto store = installed / "saved_data";
    const auto replays = installed / course_content_directory(downhill) / "replays";
    fs::create_directories(store);
    fs::create_directories(replays);
    fs::create_directories((installed / ramp).parent_path());
    write_new(installed / downhill, "");
    write_new(installed / ramp, "");
    write_new(replays / "replay_0.dat", "original");
    write_new(installed / "boarderzone-edition.txt", "Boarder Zone\n");
    std::vector<TimeRow> rows{{"Slower", "Night", "2001/1/2", {1, 2, 110}, true},
                              {"Invalid", "Night", "2001/1/2", {1, 1, 30}, true},
                              {"Tied first", "Night", "2001/1/2", {1, 2, 100}, false},
                              {"Tied second", "Day", "2001/1/3", {1, 2, 100}, true}};
    for (unsigned i = 0; i < 100; ++i) rows.push_back({"Later", "Night", "2001/1/3", {1, 2, 200.f + i}, false});
    write_new(store / table, encode_times(rows));
    std::vector<TrickRow> scores{{"Low", "Night", "2001/0/1", {1, 0, 0, 2}},
                                 {"High", "Day", "2001/0/2", {4, 0, 0, 6}},
                                 {"Tied", "Day", "2001/0/3", {7, 0, 0, 3}}};
    scores.resize(100, {"Middle", "Day", "2001/0/4", {2, 0, 0, 3}});
    scores.push_back({"High", "Night", "2001/0/5", {3.f, -1e37f, 4.f, 1e37f}});
    write_new(store / "alpine_ramp_easy_high_scores.txt", encode_scores(scores));
    const Installation game(installed);
    RecordBook book(game, downhill, records);
    const auto leaderboard = book.summary().at("records");
    require(leaderboard.size() == 100 && leaderboard[0].at("rider") == "Tied first" &&
            !leaderboard[0].contains("slot") && leaderboard[1].at("slot") == 0 &&
            leaderboard[2].at("slot") == 1 && leaderboard.back().at("times")[2] == 296,
            "Invalid split, tie, replay flag or cap mishandled");
    require(book.has_ghost(game, 0) && !book.has_ghost(game, 1) &&
            book.ghost(game, 0) == replays / "replay_0.dat", "Installed ghost or missing recording misidentified");
    const auto tricks = RecordBook(game, ramp, records).summary();
    const auto& ranked = tricks.at("records");
    require(ranked.size() == 101 && ranked[0].at("rider") == "High" && ranked[0].at("total") == 10 &&
            ranked[1].at("rider") == "Tied" && ranked.back().at("rider") == "Low",
            "Trick totals must sort stably without the time table's 100-row cap");
    require(ranked[2].at("rider") == "High" && ranked[2].at("light") == "Night" && ranked[2].at("total") == 7,
            "Reloaded scores must rank every namesake using the saved column order");
    require(!fs::exists(records), "Reading records wrote to disk");

    const auto races = scratch.root / "races";
    RecordBook race(game, downhill, races);
    std::array<RaceResult, 6> grid{{
        {.times = {22, 53, 99}, .crossed = true, .name = "Craig"},
        {.times = {14, 31, 60}, .crossed = true, .name = "craig"},
        {.times = {20, 54, 100}, .crossed = true, .name = "Craig"},
        {.times = {0, 55, 96}, .crossed = true, .name = "Craig"},
        {.times = {23, 57, 100}, .crossed = true, .name = "Craig"},
        {.times = {11, 25, 55}, .crossed = true, .name = "Mike"}
    }};
    std::uint32_t seed = 1;
    classify_race(grid, 4, seed);
    const auto entry = race.finish_race(grid, 4, "night");
    const auto times = race.times();
    require(entry.at("revision") == 1 && entry.at("place") == 5 && times.size() == 103 &&
            times[0].times[2] == 99 && times[1].rider == "Tied first" && times[2].has_replay &&
            times[3].times[0] == 20 && times[4].times[0] == 23 && times[4].light == "Night" &&
            !times[4].has_replay, "Race times lost lane identity, exact-name filtering, ties or a single publication");
    RecordBook next(game, downhill, races);
    require(next.times().size() == 100 && next.times()[4].times == times[4].times,
            "Race rows were not saved together before the next load's cap");

    std::array<RaceResult, 3> missed{{
        {.name = "Craig"}, {.times = {0, 35, 73}, .crossed = true, .name = "Craig"},
        {.times = {20, 40, 65}, .crossed = true, .name = "Mike"}
    }};
    classify_race(missed, 1, seed);
    const auto missed_entry = next.finish_race(missed, 1, "day");
    require(missed_entry.at("revision") == 2 && missed_entry.at("eligible") == false &&
            !missed_entry.contains("place") && next.times().size() == 101 &&
            next.times().front().times == std::array{1.f, 43.f, 85.f} && next.times().front().rider == "Craig",
            "Missed checkpoint lost the synthesized namesake or awarded its place to the human");

    std::array<RaceResult, 2> excluded{{
        {.times = {0, 25, 73}, .crossed = true, .name = "Craig"},
        {.times = {20, 40, 65}, .crossed = true, .name = "Mike"}
    }};
    classify_race(excluded, 0, seed);
    const auto no_entry = next.finish_race(excluded, 0, "day");
    require(no_entry.at("eligible") == false && !no_entry.contains("place") &&
            no_entry.at("revision") == 2 && next.times().size() == 101,
            "A race without an eligible matching row created a revision");
    reject([&] { next.finish_race({}, 0, "day"); });

    // The previous merge can save more than 100 rows, but the overflow
    // cannot beat a new arrival when the same record book is used again.
    require(next.times().back().times[2] == 293.f, "Expected a saved time outside the load cap");
    std::array<RaceResult, 1> tied_overflow{{
        {.times = {25, 60, 293}, .crossed = true, .name = "Craig"}
    }};
    classify_race(tied_overflow, 0, seed);
    const auto replacement = next.finish_race(tied_overflow, 0, "day");
    require(replacement.at("revision") == 3 && replacement.at("place") == 101 && next.times().size() == 101 &&
            next.times()[99].times[2] == 292.f && next.times().back().times == tied_overflow.front().times,
            "A subsequent merge did not discard the old overflow before placing the new time");

    const auto folder = records / "Boarder Zone-village_tracks_easy_high_times";
    fs::create_directory(records);
    Snapshot first(folder, 0);
    Snapshot concurrent(folder, 0);
    write_new(first.saves() / table, encode_times(std::span(rows).first(1)));
    write_new(first.directory() / "Player.dat", "local");
    write_new(first.directory() / "slots.json", "[1,0,-1,-2,-3]");
    first.publish();
    reject([&] { concurrent.publish(); });
    RecordBook promoted(game, downhill, records);
    require(promoted.has_ghost(game, 0) && promoted.has_ghost(game, 1) && !promoted.has_ghost(game, 2) &&
            promoted.ghost(game, 0) == folder / "round-1/Player.dat" && promoted.ghost(game, 1) == book.ghost(game, 0),
            "Promotion did not preserve the original slot");
    const auto recording = folder / "round-1/Player.dat";
    fs::remove(recording);
    require(!promoted.has_ghost(game, 0) && promoted.has_ghost(game, 1),
            "Missing private recording still offered or hid an unrelated slot");
    fs::create_symlink(replays / "replay_0.dat", recording);
    require(!promoted.has_ghost(game, 0), "Replay probe followed a private symlink");
    reject([&] { promoted.ghost(game, 0); });
    fs::remove(replays / "replay_0.dat");
    require(!promoted.has_ghost(game, 1), "Stale installation index offered a missing replay");
    fs::remove(installed / "boarderzone-edition.txt");
    write_new(installed / "boarderzone-edition.txt", "Supreme Snowboarding\n");
    require(RecordBook(game, downhill, records).summary().at("revision") == 0, "Editions shared a leaderboard");
    fs::remove(installed / "boarderzone-edition.txt");
    write_new(installed / "boarderzone-edition.txt", "Boarder Zone\n");
    Snapshot broken(folder, 1);
    write_new(broken.saves() / table, "{}");
    write_new(broken.directory() / "slots.json", "[3,0,-1,-2,-3]");
    broken.publish();
    reject([&] { RecordBook invalid(game, downhill, records); });
    reject([&] { Snapshot stale(folder, 1); });
}

void trick_course_tables() {
    Workspace scratch(fs::temp_directory_path() / "trick-course-tables");
    constexpr auto air = "data/levels/tracks/ramp/resource_config.txt";
    constexpr auto pipe = "data/levels/tracks/halfpipe/resource_config.txt";
    constexpr auto fresh = "data/levels/new-course/ramp/resource_config.txt";
    const auto installed = scratch.root / "installed", records = scratch.root / "records";
    for (const auto* config : {air, pipe, fresh}) {
        fs::create_directories((installed / config).parent_path());
        write_new(installed / config, "");
    }
    const auto store = installed / "saved_data";
    fs::create_directories(store);
    const std::array air_rows{TrickRow{"Jumper", "Day", "2001/0/1", {1, 2, 3, 4}}};
    // .04f + .01f is exactly halfway between adjacent binary32 totals.
    // The positive third file column of the second row is too small to
    // change that sum at 53 bits, but would tip the rank at 64 bits.
    const std::array pipe_rows{
        TrickRow{"Pipe rider", "Night", "2001/0/2", {0, .01f, 0, .04f}},
        TrickRow{"Pipe rider", "Day", "2001/0/3", {0, .01f, 0x1p-60f, .04f}},
        TrickRow{"Higher rider", "Day", "2001/0/4", {.05f, 0, 0, 0}},
    };
    write_new(store / "tracks_ramp_easy_high_scores.txt", encode_scores(air_rows));
    write_new(store / "tracks_halfpipe_easy_high_scores.txt", encode_scores(pipe_rows));

    const Installation game(installed);
    const RecordBook air_book(game, air, records), pipe_book(game, pipe, records), fresh_book(game, fresh, records);
    const auto ranked = pipe_book.scores();
    require(air_book.scores().size() == 1 && air_book.scores().front().rider == "Jumper" && ranked.size() == 3,
            "A level named tracks must still select the two different judged-event tables");
    require(ranked[0].rider == "Higher rider" && ranked[0].total() == .05f &&
            ranked[1].rider == "Pipe rider" && ranked[1].light == "Night" && ranked[1].total() == 0x1.999998p-5f &&
            ranked[2].rider == "Pipe rider" && ranked[2].light == "Day" && ranked[2].total() == 0x1.999998p-5f,
            "Reloaded Halfpipe grades did not round to a stable tie behind the higher score");
    require(fresh_book.scores().empty() && !fs::exists(records),
            "A course without installed scores must start empty without creating a record folder");
}
void repeated_time_result() {
    Workspace scratch(fs::temp_directory_path() / "repeat-time-record");
    for (const auto edition : {"Boarder Zone", "Supreme Snowboarding"}) {
        const auto installed = scratch.root / edition;
        const auto records = scratch.root / "records";
        fs::create_directories((installed / downhill).parent_path());
        write_new(installed / downhill, "");
        write_new(installed / "boarderzone-edition.txt", std::string(edition) + '\n');
        const Installation game(installed);
        fs::create_directories(records);
        const auto folder = records / (game_edition(game) + "-village_tracks_easy_high_times");
        Snapshot original_native(folder, 0);
        write_new(original_native.saves() / table, R"({"Old\rider",1,2,199,"Night","2001/1/2",0})");
        write_new(original_native.directory() / "slots.json", "[0,-1,-2,-3,-4]");
        original_native.publish();
        RecordBook book(game, downhill, records);
        constexpr auto first = std::array{21.f, 53.f, 100.0004f};
        constexpr auto next = std::array{20.f, 50.f, 100.f};
        constexpr auto newest = std::array{19.f, 49.f, 99.f};
        std::array<RaceResult, 1> selected{{{.times = first, .crossed = true, .name = "Craig"}}};
        std::uint32_t seed = 1;
        classify_race(selected, 0, seed);
        require(book.finish_race(selected, 0, "night").at("place") == 1 &&
                time_attack_target(book.clocks()) == first,
                "The first result did not set the live record at full precision");

        selected.front().times = next;
        classify_race(selected, 0, seed);
        require(book.finish_race(selected, 0, "day").at("place") == 2 &&
                time_attack_target(book.clocks()) == std::array{21.f, 53.f, 100.f},
                "A namesake overtook the saved best time's rounded tie");

        selected.front().times = newest;
        classify_race(selected, 0, seed);
        require(book.finish_race(selected, 0, "day").at("place") == 1 &&
                time_attack_target(book.clocks()) == newest,
                "A strictly faster result did not become the current best time");
        const RecordBook hall_of_fame(game, downhill, records);
        const auto rows = hall_of_fame.times();
        require(rows.size() == 4 && rows[0].times == newest &&
                rows[1].light == "Night" && rows[2].times == next && rows[3].rider == R"(Old\rider)" &&
                !hall_of_fame.summary().at("records")[0].contains("slot"),
                "The Hall of Fame lost the legacy raw name, newly ranked times or ghost flags");
    }
}
void timed_ghost_runout(const Installation& game, const fs::path& installation) {
    Workspace scratch(fs::temp_directory_path() / "time-attack-ghost-runout");
    const auto directory = course_content_directory(downhill);
    constexpr auto rider = "data/characters/akiko/plrcnf.txt";
    constexpr auto board = "data/boards/board_1/boardcnf.txt";
    LiveRide ride(game, downhill, rider, board, "night", true);
    // The Guide supplies steering targets only. The actual gate crossings
    // and elapsed time come from live movement on the installed course.
    const auto line = read_trajectory(game.require(directory + "replays/guide.dat"));
    const auto approach_finish = [&](LiveRide& attempt) {
        DiagnosticPilot pilot(line);
        for (unsigned tick = 0; tick < 22000 && !attempt.frame().terminal(); ++tick) {
            const auto input = pilot.steer(tick, attempt.frame());
            attempt.step(input.keys, input.recover);
        }
    };
    approach_finish(ride);
    const auto times = ride.scored_times();
    require(ride.frame().phase == RacePhase::finished && eligible_race_time(times),
            "Guide-steered Time Attack did not produce an eligible finish");

    const auto records = scratch.root / "records";
    const auto folder = records / (game_edition(game) + "-village_tracks_easy_high_times");
    fs::create_directory(records);
    Snapshot initial(folder, 0);
    std::ostringstream rows;
    rows.precision(std::numeric_limits<float>::max_digits10);
    const auto row = [&](std::string_view name, float factor, bool ghost) {
        rows << '"' << name << '"';
        for (float time : times) rows << ',' << time * factor;
        rows << ",\"Night\",\"2001/1/2\"," << int(ghost);
    };
    rows << '{';
    for (unsigned slot = 0; slot < 4; ++slot) {
        row("Faster", .5f, true);
        rows << ',';
    }
    row("Incumbent", 1.f, false);
    rows << ',';
    row("Displaced", 2.f, true);
    rows << '}';
    write_new(initial.saves() / table, rows.str());
    write_new(initial.directory() / "slots.json", "[0,-1,-2,-3,-4]");
    initial.publish();

    const auto crossing_tick = ride.frame().tick;
    const auto crossing_pose = ride.frame().display_position();
    const auto crossing_position = ride.frame().position;
    for (unsigned tick = 0; tick < 8; ++tick) ride.ride_out({}, nullptr, true);
    const auto last_pose = ride.frame().display_position();
    require(crossing_pose != last_pose, "Ghost fixture did not move after the finish");

    constexpr auto challenger = "Challenger\" \\";
    RecordBook book(game, downhill, records);
    auto entry = book.finish(ride, challenger, "night", false);
    require(entry.at("place") == 6 && entry.at("replay_slot") == 4 && !entry.contains("slot"),
            "A tied finish displaced the incumbent or skipped consent for the last slot");
    auto wrong_result = entry;
    wrong_result["place"] = 5;
    reject([&] { book.keep_replay(ride, wrong_result); });
    wrong_result = entry;
    wrong_result["replay_slot"] = 3;
    reject([&] { book.keep_replay(ride, wrong_result); });
    book.keep_replay(ride, entry);
    const RecordBook reloaded(game, downhill, records);
    const auto ranked = reloaded.summary().at("records");
    require(entry.at("slot") == 4 && ranked[4].at("rider") == "Incumbent" &&
            !ranked[4].contains("slot") && ranked[5].at("rider") == challenger && ranked[5].at("slot") == 4,
            "Replacing the last ghost changed tied leaderboard order or selected the wrong row");

    const auto ghost = read_replay_motion(reloaded.ghost(game, 4));
    const auto exported = scratch.root / "export.dat";
    ride.save_replay(exported, challenger);
    const auto standalone = read_replay_motion(exported);
    const auto same_position = [](const TrackPoint& point, const glm::vec3& position) {
        return point.x == position.x && point.y == position.y && point.z == position.z;
    };
    require(ghost.rider == challenger && ghost.points.size() == crossing_tick + 8 &&
            standalone.points.size() == crossing_tick && ghost.markers == standalone.markers &&
            ghost.markers.size() == 3 && ghost.markers.back() == crossing_tick - 1 &&
            same_position(ghost.points.at(crossing_tick - 1), crossing_pose) &&
            same_position(standalone.points.back(), crossing_pose) && same_position(ghost.points.back(), last_pose),
            "The book ghost lost the runout poses or the standalone export moved its finish");

    const auto missed_overlay = scratch.root / "missed";
    const auto objects = missed_overlay / directory / "object_data.txt";
    fs::create_directories(objects.parent_path());
    write_new(objects,
        "Player_Start_Location { loc={741,0,224}; }; Player_Start_Location { loc={731,0,225}; };"
        "Start_Point { loc={731,0,225.1}; }; Finish_Point { loc={731,0,226.3}; };"
        "Check_Point_1 { loc={731,0,226.65}; };");
    const Installation missed_game(installation, {missed_overlay});
    LiveRide missed(missed_game, downhill, rider, board, "night", true);
    for (unsigned tick = 0; tick < 500 && !missed.frame().terminal(); ++tick) missed.step({});
    require(missed.frame().phase == RacePhase::missed_checkpoint, "Fixture did not miss its later checkpoint");
    missed.ride_out({});
    reject([&] { book.finish(missed, "Missed", "night", true); });
    const RecordBook after_miss(game, downhill, records);
    require(after_miss.summary() == reloaded.summary() && after_miss.ghost(game, 4) == reloaded.ghost(game, 4),
            "A missed checkpoint published a result or replaced the last ghost");

    // Replace the course's CP2 planes with one inside the observed coast.
    // The same steering, physical finish and runout inputs are used twice.
    const auto late_overlay = scratch.root / "late";
    const auto late_objects = late_overlay / directory / "object_data.txt";
    fs::create_directories(late_objects.parent_path());
    const auto gate = crossing_position + .5f * (ride.frame().position - crossing_position);
    require(gate.z > crossing_position.z, "Fixture must coast past the late gate");
    std::ifstream authored(game.require(directory + "object_data.txt"), std::ios::binary);
    const std::string placements((std::istreambuf_iterator<char>(authored)), {});
    std::ostringstream late_gate;
    late_gate.precision(std::numeric_limits<float>::max_digits10);
    late_gate << "\nCheck_Point_2 { loc={" << gate.x << ",0," << gate.z << "}; };\n";
    write_new(late_objects,
              std::regex_replace(placements, std::regex(R"(\bCheck_Point_2\b)", std::regex::icase), "Ignored_Gate") +
                  late_gate.str());

    const Installation late_game(installation, {late_overlay});
    LiveRide late(late_game, downhill, rider, board, "night", true);
    late.enable_review();
    approach_finish(late);
    const auto late_crossing = late.frame().tick;
    require(late.frame().phase == RacePhase::missed_checkpoint && late.posted_times()[1] == 0,
            "The late gate must leave CP2 missing at the finish");
    for (unsigned tick = 0; tick < 8; ++tick) late.ride_out({}, nullptr, true);
    const auto late_times = late.posted_times();
    require(eligible_race_time(late_times) && late_times[1] == late_times[2] && late.scored_times()[1] == 0,
            "The coast must post CP2 at the stopped clock without changing the crossing");
    const auto late_marker = late.review().path.markers.back();
    require(late_marker >= late_crossing && late_marker + 1 < late.scene_tick(),
            "The fixture must retain samples beyond the late CP2 marker");

    const auto late_records = scratch.root / "late-records";
    const auto late_folder = late_records / folder.filename();
    fs::create_directory(late_records);
    Snapshot earlier(late_folder, 0);
    const std::array earlier_times{TimeRow{"Earlier", "Night", "2001/1/2", {1, 6, 11}, true}};
    write_new(earlier.saves() / table, encode_times(earlier_times));
    const auto earlier_path = snapshot_directory(late_folder, 1) / "Player.dat";
    fs::copy_file(reloaded.ghost(game, 4), earlier.directory() / "Player.dat");
    write_new(earlier.directory() / "slots.json", "[1,0,-1,-2,-3]");
    earlier.publish();

    RecordBook late_book(late_game, downhill, late_records);
    reject([&] { late_book.finish(missed, "Missed", "night", true); });
    auto late_entry = late_book.finish(late, "Late CP2", "night", false);
    require(late_entry.at("revision") == 2 && late_entry.at("place") == 2 &&
            late_entry.at("replay_slot") == 1 && !late_entry.contains("slot") &&
            late_book.times().back().times == late_times,
            "Time Attack must stage the post-runout splits before consent");
    late_book.keep_replay(late, late_entry);
    const auto written = read_times(snapshot_directory(late_folder, 3) / "Saved_Data" / table);
    require(late_entry.at("revision") == 3 && late_entry.at("slot") == 1 && written.size() == 2 &&
            written.back().rider == "Late CP2" && written.back().has_replay &&
            written.back().times[1] == written.back().times[2],
            "Consent must promote the posted result, without duplicating it or making the splits strictly increasing");

    const RecordBook late_reloaded(late_game, downhill, late_records);
    require(late_reloaded.times().size() == 1 && late_reloaded.times().front().rider == "Earlier" &&
            late_reloaded.ghost(late_game, 0) == earlier_path,
            "Strict reload must filter the late row without losing the earlier score or ghost");
    const auto late_ghost = read_replay_motion(late_reloaded.ghost(late_game, 1));
    require(late_ghost.rider == "Late CP2" && late_ghost.markers == late.review().path.markers &&
            late_ghost.points.size() == late.scene_tick() &&
            same_position(late_ghost.points.back(), late.frame().display_position()),
            "Numbered ghost reload must retain the late CP2 marker and real trailing poses");
}

void repeated_trick_result(const Installation& game) {
    constexpr auto course = "data/levels/village/ramp/resource_config.txt";
    constexpr auto filename = "village_ramp_easy_high_scores.txt";
    Workspace scratch(fs::temp_directory_path() / "repeat-trick-score");
    Snapshot initial(scratch.root / (game_edition(game) + "-village_ramp_easy_high_scores"), 0);
    write_new(initial.saves() / filename, "{}");
    initial.publish();

    LiveRide ride(game, course, "data/characters/akiko/plrcnf.txt", "data/boards/board_1/boardcnf.txt", "night");
    for (int tick = 0; tick < 4000 && !ride.frame().terminal(); ++tick)
        ride.step({.jump = tick >= 564 && tick < 639});
    require(ride.frame().phase == RacePhase::finished && ride.frame().score,
            "The seeded jump did not produce a finished trick run");

    RecordBook book(game, course, scratch.root);
    const auto first = book.finish(ride, "Rider", "night", false);
    require(first.at("place") == 1 && book.scores().size() == 1 &&
            book.scores().front().components == ride.frame().score->components,
            "New score was not presented at live precision");

    const RecordBook reloaded(game, course, scratch.root);
    const auto saved = reloaded.scores().front().components;
    require(saved != book.scores().front().components, "The seeded score did not exercise disk rounding");
    const auto place = book.scores().front().total() > reloaded.scores().front().total() ? 1 : 2;
    const auto second = book.finish(ride, "Rider", "day", false);
    require(second.at("place") == place && book.scores().size() == 2 &&
            book.scores()[place - 1].light == "Day" &&
            book.scores()[place - 1].components == ride.frame().score->components &&
            book.scores()[2 - place].light == "Night" && book.scores()[2 - place].components == saved,
            "Next score did not reload its namesake at disk precision or lost the new result's place");
}
} // namespace

int main(int argc, char** argv) try {
    legacy_tables();
    tables();
    trick_course_tables();
    repeated_time_result();
    for (int i = 1; i < argc; ++i) {
        const Installation game(argv[i]);
        repeated_trick_result(game);
        timed_ghost_runout(game, argv[i]);
    }
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
