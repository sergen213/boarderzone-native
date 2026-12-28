#include "record_book.hpp"
#include "live_ride.hpp"
#include "race_field.hpp"
#include "snapshot.hpp"
#include <iostream>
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
    for (int i = 1; i < argc; ++i) repeated_trick_result(Installation(argv[i]));
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
