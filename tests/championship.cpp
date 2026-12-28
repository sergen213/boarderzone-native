#include "championship.hpp"
#include "race_field.hpp"
#include "save_data.hpp"
#include "snapshot.hpp"
#include "workspace.hpp"
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <nlohmann/json.hpp>

namespace {
using namespace boarder;
void require(bool condition, const char* error) {
    if (!condition) throw std::logic_error(error);
}
void reject(auto action) {
    try { action(); }
    catch (const std::runtime_error&) { return; }
    throw std::logic_error("Invalid or stale championship was accepted");
}

void lighting() {
    using Draw = Championship::LightingDraw;
    Championship session;
    // With seed 1 the first two 15-bit results are 41 and 18467.
    session.seed = 1;
    require(session.draw_lighting(Draw::Qualification) == "cloudy" && session.lighting == "cloudy",
            "Qualification didn't set the race daytime from its own lighting table");
    require(session.draw_lighting(Draw::Exhibition) == "cloudy" && session.lighting == "cloudy",
            "Exhibition didn't continue the same random stream");
    require(session.draw_lighting(Draw::Exhibition) == "sunset" && session.lighting == "cloudy",
            "Exhibition changed the downhill daytime");
    session.seed = 1;
    require(session.draw_lighting(Draw::Downhill) == "night" && session.lighting == "night",
            "Practice didn't set the race daytime");
}

void copy_profile() {
    Workspace parent(fs::temp_directory_path() / "championship-copy");
    const auto root = parent.root / "game";
    const auto source = parent.root / "Original";
    const auto destination = parent.root / "Backup";
    fs::create_directory(root);
    Championship session;
    session.career.human = {"Alex", "Alex", "Board_1"};
    session.career.human.standings[1] = {16, 2};
    session.career.completed = {1, 53, 2, 1};
    session.career.opponents.push_back({R"(Rival "A"\)", "Alex", "Board_2"});
    session.unlocks.emplace();
    session.unlocks->boards = {{"Board_1", true}, {"Board_2", false}};
    session.highest_club = 2;
    session.lighting = "night";
    session.seed = 923;
    save_championship(source, session);
    session.qualify_for_race(Installation(root), Qualifier::Skip, {});
    save_championship(source, session);
    write_new(source / "private.txt", "not part of a save");
    const auto latest = source / "round-2/Saved_Data";
    fs::create_symlink(source / "private.txt", latest / "extra");

    const auto copy = [&](const fs::path& from, const fs::path& to) {
        copy_championship(root, from, session.revision, to, "Noël");
    };
    reject([&] { copy_championship(root, source, 1, destination, "Stale"); });
    reject([&] { copy_championship(root, source, session.revision, destination, "Invalid\nName"); });
    require(!fs::exists(destination), "Published a stale or invalid copy");
    reject([&] { copy(source, source / "round-3"); });
    reject([&] { copy(source, root / "profile"); });
    const auto empty = parent.root / "empty";
    fs::create_directory(empty);
    reject([&] { copy(source, empty); });
    require(fs::is_empty(empty), "Claimed an existing empty folder");
    fs::create_directory_symlink(parent.root, parent.root / "link");
    reject([&] { copy(parent.root / "link/Original", destination); });
    reject([&] { copy(source, parent.root / "link/Backup"); });
    fs::create_symlink("missing", parent.root / "dangling");
    reject([&] { copy(source, parent.root / "dangling"); });
    require(fs::is_symlink(parent.root / "dangling"), "Replaced a dangling link");

    copy(source, destination);
    reject([&] { copy(source, destination); });
    auto saved = load_championship(destination);
    auto expected = session.career;
    expected.human.name = "Noël";
    require(saved.career == expected && saved.revision == 1 && saved.seed == session.seed &&
            saved.lighting == session.lighting && saved.highest_club == session.highest_club &&
            saved.qualifier == session.qualifier && saved.grid.order == session.grid.order &&
            saved.unlocks == session.unlocks, "Lost championship state when copying a qualified player");
    const auto saves = destination / "round-1/Saved_Data";
    require(inspect_save_data(saves / "Saved_Players.txt").at("players")[0].at("name") == "Noël",
            "Copy retained the old player index");
    require(!fs::exists(destination / "private.txt") && !fs::exists(fs::symlink_status(saves / "extra")),
            "Copied unrelated files from the source");
    saved.finish_race(std::array<std::size_t, 2>{1, 0});
    save_championship(destination, saved);
    const auto original = load_championship(source);
    require(original.career == session.career && original.revision == 2 && original.qualifier == Qualifier::Skip,
            "Advancing a copy changed its source");

    fs::rename(latest / "Savegame_0.sav", latest / "original.sav");
    fs::create_symlink("original.sav", latest / "Savegame_0.sav");
    reject([&] { copy(source, parent.root / "Redirected"); });
    require(!fs::exists(parent.root / "Redirected"), "Published a copy of a linked save");
}

void windows_export() {
    Workspace parent(fs::temp_directory_path() / "championship-export");
    const auto root = parent.root / "game";
    const auto profile = parent.root / "native";
    const auto destination = parent.root / "Windows copy";
    fs::create_directories(root / "data/characters/alex");
    fs::create_directories(root / "data/boards/red");
    fs::create_directories(root / "data/boards/blue");
    write_new(root / "data/characters/alex/plrcnf.txt", "");
    write_new(root / "data/boards/red/boardcnf.txt", "");
    write_new(root / "data/boards/blue/boardcnf.txt", "");
    write_new(root / "data/boards/board_types.txt",
              R"(board {board_config_file="Data/Boards/red/boardcnf.txt";};)"
              R"(board {board_config_file="Data/Boards/blue/boardcnf.txt";};)");
    const Installation game(root);
    Championship session;
    session.career.human = {"Noël", "Alex", "Blue"};
    session.career.completed = {1, 0xfedcba98u, 2, 1};
    session.career.human.standings[1] = {16, 2};
    session.career.opponents.push_back({"Rival", "Alex", "Red", {}, .12345678f});
    session.unlocks = Unlocks{7, {true, false, true}, {{"Blue", true}, {"Red", false}}};
    save_championship(profile, session);
    session.qualify_for_race(game, Qualifier::Skip, {});
    save_championship(profile, session);
    const auto original = profile / "round-2/Saved_Data";
    write_new(original / "private.txt", "not for export");
    const auto publish = [&](const fs::path& to) {
        export_championship(game, root, profile, to, session.revision);
    };
    reject([&] { export_championship(game, root, profile, destination, 1); });
    reject([&] { publish(profile / "export"); });
    reject([&] { publish(root / "export"); });
    fs::create_directory_symlink(root, parent.root / "linked");
    reject([&] { publish(parent.root / "linked/export"); });
    require(!fs::exists(destination) && !fs::exists(root / "export") && !fs::exists(profile / "export"),
            "Published a stale or redirected Windows export");

    publish(destination);
    const auto saves = destination / "Saved_Data";
    const auto slot = saves / "Savegame_0.sav";
    const auto players = inspect_save_data(saves / "Saved_Players.txt").at("players");
    require(players.size() == 1 && players[0].at("name") == "Noël" && players[0].at("slot") == 0,
            "Windows index did not select the exported player");
    const auto companions = import_career_companions(game, slot, 1);
    require(read_career(slot) == session.career && companions.unlocks == session.unlocks &&
            companions.indexed_name == session.career.human.name,
            "Windows export lost progress, CPU ratings or equipment order");
    require(!fs::exists(saves / "track-mask.txt") && !fs::exists(saves / "private.txt") &&
            !fs::exists(destination / "session.json") && !fs::exists(destination / "round-1"),
            "Export copied native metadata or unrelated files");
    require(load_championship(profile).qualifier == Qualifier::Skip, "Export consumed the native qualifying grid");

    session.career.human.name = "Different";
    save_championship(profile, session);
    reject([&] { publish(destination); });
    require(read_career(slot).human.name == "Noël", "Replaced an existing export");
    const auto invalid = parent.root / "invalid";
    session.career.opponents.front().name = "A\\new";
    save_championship(profile, session);
    reject([&] { publish(invalid); });
    session.career.opponents.front().name = "Rival";
    session.career.human.name = "B\\test";
    save_championship(profile, session);
    reject([&] { publish(invalid); });
    session.career.human.name = "B\"test";
    save_championship(profile, session);
    reject([&] { publish(invalid); });
    session.career.human.name = "Noël";
    session.unlocks->track_mask = 0xffffffffu;
    save_championship(profile, session);
    reject([&] { publish(invalid); });
    session.unlocks->track_mask = 3;
    session.qualifier.reset();
    session.career.opponents.clear();
    save_championship(profile, session);
    reject([&] { publish(invalid); });
    require(!fs::exists(invalid), "Published a partial Windows export");
}

void storage() {
    Workspace parent(fs::temp_directory_path() / "championship-test");
    const auto path = parent.root / "Joueur 1";
    const Installation game(parent.root);
    Championship session;
    session.career.human = {"Noël", "Alex", "Board_1"};
    session.career.completed[1] = 83;
    session.career.completed[2] = 2;
    session.career.human.standings[1] = {10, 2};
    session.unlocks.emplace();
    for (const auto id : {"Board_1", "Board_2", "Board_3", "Board_4", "Board_5", "Board_8", "Board_10", "Board_11"})
        session.unlocks->boards.emplace_back(id, session.unlocks->boards.size() < 4);
    session.career.opponents.push_back({"Rival", "Alex", "Board_2"});
    save_championship(path, session);
    auto stale = load_championship(path);
    require(stale.career == session.career, "Changed save while reading the first generation");
    const auto index = inspect_save_data(path / "round-1/Saved_Data/Saved_Players.txt");
    require(index.at("players").at(0).at("name") == "Noël", "Save/index name mismatch");
    auto collision = session;
    collision.revision = 0;
    reject([&] { save_championship(path, collision); });
    require(stale.lighting == "day", "The initial race should be in daylight");
    constexpr std::array next_lighting{"night", "cloudy", "sunset"};
    std::size_t race = 0;
    for (std::string_view course : {"alpine", "forest", "village"}) {
        require(session.course().contains(course), "Unexpected race order");
        const auto previous = session.lighting;
        const auto seed = session.seed;
        session.qualify_for_race(game, Qualifier::Skip, {});
        save_championship(path / "", session);
        session = load_championship(path / "");
        require(session.seed == seed && session.lighting == previous, "Skipping qualification rerolled the lighting");
        require(session.grid.order == std::vector<std::size_t>{0, 1} && session.qualifier == Qualifier::Skip,
                "Lost qualification on reload");
        reject([&] { session.qualify_for_race(game, Qualifier::Skip, {}); });
        const auto result = session.finish_race(std::array<std::size_t, 2>{1, 0});
        require(result.place == 1 && result.points == 10 && result.ceremony == (course == "village"),
                "Wrong transition on series end");
        save_championship(path, session);
        session = load_championship(path);
        require(!session.qualifier && session.grid.order.empty(), "Old grid leaked to next race");
        require(session.lighting == next_lighting[race++], "Lost the next race's lighting on reload");
    }
    require(session.highest_club == 2 && session.course().contains("alpine/tracks/medium/") &&
            session.career.completed[1] == 83, "Promotion or independent counter lost");
    require(session.unlocks && session.unlocks->boards.at(6).second && !session.unlocks->boards.at(7).second &&
            session.unlocks->levels[1] && !session.unlocks->levels[2], "Lost earned boards or level during reload");
    const auto exhibitions = session.summary().at("exhibitions");
    const auto& air = exhibitions.at("air");
    const auto& pipe = exhibitions.at("pipe");
    require(air.at("club") == 2 && air.at("completed") == 2 && air.at("points") == 10 &&
            air.at("course") == "data/levels/forest/ramp/resource_config.txt" &&
            air.at("standings").size() == 1 && air.at("standings")[0].at("human") == true &&
            pipe.at("club") == 1 && pipe.at("completed") == 0 && pipe.at("standings")[1].at("human") == true,
            "Exhibition stage, tie order or roster changed during downhill series");
    auto invalid = session;
    invalid.career.completed[3] = 3;
    reject([&] { save_championship(path, invalid); });
    reject([&] { save_championship(path, stale); });
    require(load_championship(path).career == session.career, "Stale writer changed the latest generation");
    session.career.human.name = "Invalid\nName";
    reject([&] { save_championship(path, session); });
    require(load_championship(path).revision == 7, "Partial snapshot became current");
    fs::create_directory_symlink("round-1", path / "round-8");
    reject([&] { load_championship(path); });
}

void repeated_name_snapshot() {
    Workspace parent(fs::temp_directory_path() / "boarder-repeated-name");
    const auto path = parent.root / "profile";
    Championship session;
    session.career.human = {"Alex", "Alex", "Board_1"};
    session.career.opponents.push_back({"Rival", "Alex", "Board_2"});
    session.career.opponents.push_back({"Rival", "Alex", "Board_1"});
    const std::array<std::size_t, 3> order{0, 1, 2};
    award_race(session.career, order, session.seed, session.standings, Discipline::BigAir);
    save_championship(path, session);
    const auto live = session.summary().at("exhibitions").at("air").at("standings");
    const auto restored = load_championship(path);
    const auto saved = restored.summary().at("exhibitions").at("air").at("standings");
    require(live[0].at("points") == 16 && live[1].at("human") == true &&
            saved[0].at("human") == true && saved[1].at("points") == 0 && saved[2].at("points") == 0,
            "Saving must preserve live standings while reopening from the last name-matched totals");
    session.enter_series(Discipline::Halfpipe);
    require(session.summary().at("exhibitions").at("air").at("standings") == saved,
            "Switching series must discard live duplicate-name totals");
}

void standings_round_trip() {
    Workspace parent(fs::temp_directory_path() / "boarder-standings");
    const auto path = parent.root / "profile";
    Championship session;
    session.career.human = {"Alex", "Alex", "Board_1"};
    session.career.opponents.push_back({"Rival", "Alex", "Board_2"});
    const std::array<std::size_t, 2> win{1, 0}, lose{0, 1};
    auto air = [&](auto order) {
        return award_race(session.career, order, session.seed, session.standings, Discipline::BigAir);
    };
    air(win);
    save_championship(path, session);
    session = load_championship(path);
    const auto second = air(lose);
    require(second.standing == 1, "Save lost the previous leader in a tied exhibition");
    save_championship(path, session);
    session = load_championship(path);
    const auto table = session.summary().at("exhibitions").at("air").at("standings");
    require(table[0].at("human") == true && table[0].at("points") == table[1].at("points"),
            "Tied results changed order on resume");
    auto corrupt = session;
    corrupt.standings.disciplines[1] = {1, 1};
    reject([&] { save_championship(path, corrupt); });
    corrupt = session;
    ++corrupt.career.opponents[0].standings[1].points;
    reject([&] { save_championship(path, corrupt); });

    session.enter_series(Discipline::Halfpipe);
    require(session.summary().at("exhibitions").at("air").at("standings")[0].at("human") == false,
            "Switching series did not rebuild the previous table in roster order");
    const auto course = parent.root / session.course();
    fs::create_directories(course.parent_path());
    write_new(course, "");
    session.qualify_for_race(Installation(parent.root), Qualifier::Time, {.seconds = 25, .finished = true});
    save_championship(path, session);
    session = load_championship(path);
    require(session.summary().at("defaulted_file") == "data/levels/alpine/tracks/easy/ai_times_config.txt",
            "Lost the missing opponent settings diagnostic");
    session.finish_race(win);
    save_championship(path, session);
    session = load_championship(path);
    session.qualify_for_race(Installation(parent.root), Qualifier::Skip, {});
    require(session.finish_race(lose).standing == 1 && !session.summary().contains("defaulted_file"),
            "Downhill tie or completed qualifying state changed after resume");

    const auto metadata = path / "round-4/session.json";
    auto data = nlohmann::json::parse(std::ifstream(metadata));
    for (const auto& ids : {nlohmann::json{0, 0}, nlohmann::json{1.5, 0}, nlohmann::json{1, -1},
                            nlohmann::json{0, 1}, nlohmann::json{1}}) {
        data["standing_order"][0] = ids;
        std::ofstream(metadata) << data;
        reject([&] { load_championship(path); });
    }
    data.erase("standing_order");
    data.erase("has_unlocks");
    data["version"] = 1;
    std::ofstream(metadata) << data;
    const auto legacy = load_championship(path);
    require(legacy.standings.disciplines[0].empty() && legacy.career.completed[0] == 1,
            "Older snapshots should reopen without a tie-order cache");
}

void legacy_native_literals() {
    Workspace parent(fs::temp_directory_path() / "championship-raw-literals");
    const auto path = parent.root / "old-player";
    const auto snapshot = path / "round-1";
    fs::create_directories(snapshot / "Saved_Data");
    write_new(snapshot / "Saved_Data/Savegame_0.sav",
              R"(005 {"Old\new\","Alex","Blue",0,1,0,1,0,1,0,0,0,0}{"A\101","Alex","Red",0,1,0,1,0,1,0})");
    write_new(snapshot / "session.json",
              R"({"version":3,"seed":923,"lighting":"night","highest_club":1,"has_unlocks":false,"standing_order":[[],[],[]]})");

    auto session = load_championship(path);
    require(session.career.human.name == R"(Old\new\)" && session.career.opponents.at(0).name == R"(A\101)",
            "Interpreted a backslash in a v3 snapshot as a Windows escape");
    session.career.human.name += "\"quoted\"";
    save_championship(path, session);
    require(load_championship(path).career == session.career,
            "Lost quotes or literal backslashes when resaving the legacy snapshot");
    require(inspect_save_data(path / "round-2/Saved_Data/Saved_Players.txt").at("players").at(0).at("name") ==
                session.career.human.name, "Resaving the snapshot wrote an ambiguous player index");
}

void installed(const char* root) {
    const Installation game(root);
    Championship session;
    session.career = create_career(game, "Test rider", "data/characters/akiko/plrcnf.txt",
                                   "data/boards/board_1/boardcnf.txt", session.seed);
    session.qualify_for_race(game, Qualifier::Skip, {});
    LiveRide human(game, session.course(), career_character(session.career.human), career_board(session.career.human), "night");
    RaceField race(game, session, human);
    auto first = [&] {
        for (int i = 0; i < 700; ++i) race.step({.forward = true}, false);
        require(!human.frame().released && human.frame().phase == RacePhase::running && human.frame().elapsed > 0,
                "Grid start did not precede the sixth lane release");
        const auto before_release = race.report();
        require(human.frame().velocity != glm::vec3(0) &&
                before_release.at("riders").at(race.human_lane()).at("steering_velocity") == std::array{0.f, 0.f, 0.f},
                "Rivals saw the human launch velocity before release");
        require(human.audio_input().velocity == glm::vec3(0),
                "Board sounds saw the queued launch velocity before release");
        for (int i = 0; i < 250; ++i) race.step({.forward = true}, false);
        require(human.frame().released, "Player not released after the stagger");
        const auto report = race.report();
        const auto& riders = report.at("riders");
        const auto released = human.frame().velocity;
        require(human.audio_input().velocity == released, "Board sound did not receive the released velocity");
        require(released != glm::vec3(0) && riders.at(race.human_lane()).at("steering_velocity") ==
                std::array{released.x, released.y, released.z}, "Rivals missed the published velocity after release");
        for (const auto& row : riders)
            require(row.at("gate_ticks")[0] == riders[0].at("gate_ticks")[0], "Different clocks on a shared start");
        return report;
    };
    const auto original = first();
    reject([&] { race.commit(session); });
    race.restart();
    require(first() == original, "Restart changed rival paths or retained input state");

    race.end_round(RaceField::End::quit);
    const auto raw = race.results();
    require(raw.size() == 6 && raw.back().lane == race.human_lane() && !raw.back().eligible &&
            raw[0].times[2] == 0 && !raw[0].synthesized[2], "Quit drew missing times or reordered an empty grid");
    race.restart();
    race.end_round(RaceField::End::scored);
    const auto early = race.results();
    require(race.report().at("finished_routes").empty(),
            "Retirement published synthetic standings as completed path times");
    require(early.size() == 6 && early.back().lane == race.human_lane() && early.back().times[2] == 99999 &&
            !early.back().eligible && early[0].eligible && early[0].synthesized[2] && early[0].times[2] >= 240 &&
            race.rider(0).frame().tick == 0, "Retire ran a grace period or skipped the missing-clock scorer");
    const auto round = race.commit(session);
    require(round.place == 6 && round.points == 0 && !session.qualifier, "Retire failed to consume a race");
    reject([&] { race.commit(session); });
}
} // namespace

int main(int argc, char** argv) try {
    lighting();
    standings_round_trip();
    repeated_name_snapshot();
    storage();
    copy_profile();
    legacy_native_literals();
    windows_export();
    for (int i = 1; i < argc; ++i) installed(argv[i]);
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
