#include "championship.hpp"
#include "race_field.hpp"
#include "ride_audio.hpp"
#include "ride_music.hpp"
#include "save_data.hpp"
#include "snapshot.hpp"
#include "snow_field.hpp"
#include "sound.hpp"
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
    session.fixed_clock = 0;
    save_championship(source, session);
    session.qualify_for_race(Installation(root), Qualifier::Skip, {});
    session.qualifying_placement = UINT32_MAX;
    session.qualifying_observer = {{{.125f, -2.5f, 0.f}, {-1.f, 1.f, 17.3f}}, 1};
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
            saved.fixed_clock == 0 && saved.qualifying_placement == UINT32_MAX &&
            saved.qualifying_observer == session.qualifying_observer &&
            saved.lighting == session.lighting && saved.highest_club == session.highest_club &&
            saved.qualifier == session.qualifier && saved.grid.order == session.grid.order &&
            saved.unlocks == session.unlocks, "Lost championship state when copying a qualified player");
    const auto saves = destination / "round-1/Saved_Data";
    require(inspect_save_data(saves / "Saved_Players.txt").at("players")[0].at("name") == "Noël",
            "Copy retained the old player index");
    require(!fs::exists(destination / "private.txt") && !fs::exists(fs::symlink_status(saves / "extra")),
            "Copied unrelated files from the source");
    reject([&] { saved.equip(Installation(root), "Board_2"); });
    require(saved.qualifying_placement == UINT32_MAX && saved.qualifying_observer == session.qualifying_observer &&
            saved.grid.order == session.grid.order, "Rejected equipment change invalidated the staged grid");
    saved.finish_race(std::array<std::size_t, 2>{1, 0});
    save_championship(destination, saved);
    const auto advanced = load_championship(destination);
    require(!advanced.qualifying_placement && advanced.qualifying_observer == CameraVelocityHistory{} &&
            advanced.fixed_clock == 0 && advanced.seed != session.seed,
            "Winning retained the staged grid's launch state or changed the fixed clock");
    const auto original = load_championship(source);
    require(original.career == session.career && original.revision == 2 && original.qualifier == Qualifier::Skip &&
            original.qualifying_placement == UINT32_MAX && original.qualifying_observer == session.qualifying_observer,
            "Advancing a copy changed its source");

    fs::rename(latest / "Savegame_0.sav", latest / "original.sav");
    fs::create_symlink("original.sav", latest / "Savegame_0.sav");
    reject([&] { copy(source, parent.root / "Redirected"); });
    require(!fs::exists(parent.root / "Redirected"), "Published a copy of a linked save");
}

void invalid_launch_words() {
    Workspace parent(fs::temp_directory_path() / "championship-launch-words");
    const auto path = parent.root / "profile";
    Championship session;
    session.career.human = {"Alex", "Alex", "Board_1"};
    const CameraVelocityHistory history{{{1.f, 2.f, 3.f}}, 1};
    session.qualifying_observer = history;
    reject([&] { save_championship(path, session); });
    session.qualifying_placement = 0;
    reject([&] { save_championship(path, session); });
    session.skip_qualification(Installation(parent.root));
    require(!session.qualifying_placement && session.qualifying_observer == CameraVelocityHistory{},
            "A fresh Skip grid inherited an old launch");
    session.qualifying_observer = history;
    reject([&] { save_championship(path, session); });
    session.cold_race = false;
    session.qualifying_placement = 0;
    session.qualifying_observer = {{}, 1};
    reject([&] { save_championship(path, session); });
    session.qualifying_observer = history;
    save_championship(path, session);

    using nlohmann::json;
    const auto metadata = path / "round-1/session.json";
    const auto original = json::parse(std::ifstream(metadata));
    for (const auto* key : {"fixed_clock", "qualifying_placement"}) {
        for (const auto& invalid : std::array<json, 6>{nullptr, false, -1, 1.5, 0x1'0000'0000ull, "0"}) {
            auto corrupt = original;
            corrupt[key] = invalid;
            std::ofstream(metadata) << corrupt;
            reject([&] { load_championship(path); });
        }
    }
    constexpr auto velocity_key = "race_camera_velocity", next_key = "race_camera_next";
    const auto reject_metadata = [&](const json& corrupt) {
        std::ofstream(metadata) << corrupt;
        reject([&] { load_championship(path); });
    };
    for (const auto* key : {velocity_key, next_key, "qualifying_placement"}) {
        auto corrupt = original;
        corrupt.erase(key);
        reject_metadata(corrupt);
    }
    for (const auto& invalid : std::array<json, 4>{nullptr, json::array(), json::array({{1, 2}}),
                                                   json::array({{0, 0, 1e39}})}) {
        auto corrupt = original;
        corrupt[velocity_key] = invalid;
        reject_metadata(corrupt);
    }
    for (const auto& invalid : std::array<json, 3>{-1, 1.0, 2u}) {
        auto corrupt = original;
        corrupt[next_key] = invalid;
        reject_metadata(corrupt);
    }
    auto legacy = original;
    legacy.erase(velocity_key);
    legacy.erase(next_key);
    std::ofstream(metadata) << legacy;
    const auto reopened = load_championship(path);
    require(reopened.qualifying_observer == CameraVelocityHistory{} && reopened.qualifying_placement == 0 &&
            !reopened.cold_race && reopened.grid.order == session.grid.order && reopened.seed == session.seed,
            "Legacy warm grid did not reopen without observer history");
    for (const auto type : {Qualifier::BigAir, Qualifier::Halfpipe}) {
        session.qualifier = type;
        reject([&] { save_championship(path, session); });
        auto corrupt = original;
        corrupt["qualifier"] = qualifier_name(type);
        std::ofstream(metadata) << corrupt;
        reject([&] { load_championship(path); });
    }
    auto corrupt = original;
    corrupt.erase("qualifier");
    std::ofstream(metadata) << corrupt;
    reject([&] { load_championship(path); });
}

void cold_race_profile() {
    Workspace parent(fs::temp_directory_path() / "championship-cold-race");
    const auto root = parent.root / "game";
    const auto path = parent.root / "profile";
    const auto backup = parent.root / "backup";
    fs::create_directory(root);
    const Installation game(root);
    Championship session;
    session.career.human = {"Alex", "Alex", "Board_1"};
    session.career.opponents.push_back({"Rival", "Alex", "Board_2"});
    session.fixed_clock = 0;
    session.seed = 923;
    session.lighting = "night";
    session.skip_qualification(game);
    reject([&] { session.skip_qualification(game); });
    require(session.cold_race && session.qualifier == Qualifier::Skip && !session.qualifying_placement &&
            session.grid.order == std::vector<std::size_t>{0, 1} && session.seed == 923 &&
            session.lighting == "night" && session.load_clock() == 0,
            "Direct Skip changed the clock, draw stream, lighting or grid while staging");

    for (const auto type : {std::optional<Qualifier>{}, std::optional{Qualifier::Time}}) {
        session.qualifier = type;
        reject([&] { save_championship(path, session); });
    }
    session.qualifier = Qualifier::Skip;
    session.qualifying_placement = 0;
    reject([&] { save_championship(path, session); });
    session.qualifying_placement.reset();
    save_championship(path, session);
    copy_championship(root, path, session.revision, backup, "Copy");
    auto reopened = load_championship(backup);
    require(load_championship(path).cold_race && reopened.cold_race && reopened.qualifier == Qualifier::Skip &&
            reopened.grid.order == session.grid.order && !reopened.qualifying_placement &&
            reopened.seed == 923 && reopened.load_clock() == 0 && reopened.lighting == "night",
            "Reopening or copying a cold grid lost its launch state");

    using nlohmann::json;
    const auto metadata = path / "round-1/session.json";
    const auto original = json::parse(std::ifstream(metadata));
    for (const auto& invalid : std::array<json, 5>{nullptr, 0, 1, "true", json::object()}) {
        auto corrupt = original;
        corrupt["cold_race"] = invalid;
        std::ofstream(metadata) << corrupt;
        reject([&] { load_championship(path); });
    }
    auto corrupt = original;
    corrupt.erase("qualifier");
    std::ofstream(metadata) << corrupt;
    reject([&] { load_championship(path); });
    corrupt["qualifier"] = "time";
    std::ofstream(metadata) << corrupt;
    reject([&] { load_championship(path); });
    corrupt = original;
    corrupt["qualifying_placement"] = 0;
    std::ofstream(metadata) << corrupt;
    reject([&] { load_championship(path); });
    corrupt.erase("cold_race");
    std::ofstream(metadata) << corrupt;
    const auto legacy = load_championship(path);
    require(legacy.qualifier == Qualifier::Skip && !legacy.cold_race && legacy.qualifying_placement == 0 &&
            legacy.grid.order == session.grid.order, "Legacy Skip inferred a cold reload or lost Time placement");

    reopened.finish_race(std::array<std::size_t, 2>{1, 0});
    save_championship(backup, reopened);
    const auto advanced = load_championship(backup);
    require(!advanced.cold_race && !advanced.qualifier && advanced.grid.order.empty() &&
            advanced.career.completed[0] == 1, "Consuming a race kept the cold grid staged");

    for (const auto type : {Qualifier::BigAir, Qualifier::Halfpipe}) {
        Championship trick;
        trick.career.human = session.career.human;
        trick.qualify_for_race(game, type, {.score = 150, .finished = true});
        trick.cold_race = true;
        const auto trick_path = parent.root / qualifier_name(type);
        save_championship(trick_path, trick);
        const auto saved = load_championship(trick_path);
        require(saved.qualifier == type && saved.cold_race && !saved.qualifying_placement &&
                saved.grid.results.back().score == 150, "Reopening a trick grid lost its cold start or score");
    }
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
    fs::create_directory(root / "Saved_Data");
    write_new(root / "Saved_Data/Defaults.txt", R"(default_daytime="ID_DAYTIME_SELECTION_NIGHT";)");
    Championship session;
    session.career.human = {"Noël", "Alex", "Blue"};
    session.career.completed = {1, 0xfedcba98u, 2, 1}; // Preserve the opaque second counter as-is.
    session.career.human.standings = {{{12, 2}, {16, 2}, {4, 1}}};
    session.career.opponents.push_back({"Rival", "Alex", "Red", {{{9, 2}, {}, {}}}, .12345678f});
    session.career.opponents.push_back({"Leader", "Alex", "Blue", {{{14, 2}, {}, {}}}, .9876543f});
    session.highest_club = 3;
    session.unlocks = Unlocks{7, {false, true, true}, {{"Blue", true}, {"Red", false}}};
    const auto course = root / session.course();
    fs::create_directories(course.parent_path());
    write_new(course, "");
    const Installation game(root);
    save_championship(profile, session);
    session.draw_lighting(Championship::LightingDraw::Qualification);
    session.qualify_for_race(game, Qualifier::Time, {.seconds = 35.25f, .finished = true, .finish_seconds = 36.5f});
    session.qualifying_placement = 17;
    session.qualifying_observer = {{{1.f, 2.f, 3.f}}, 1};
    save_championship(profile, session);
    const auto original = profile / "round-2/Saved_Data";
    write_new(original / "private.txt", "not for export");
    const auto publish = [&](const fs::path& to) {
        export_championship(game, root, profile, to, {}, session.revision);
    };
    reject([&] { export_championship(game, root, profile, destination, {}, 1); });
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
    const auto companions = import_career_companions(game, slot, session.career.human.standings[0].club);
    auto expected = session.career;
    expected.opponents[0].rating = .123457f;
    expected.opponents[1].rating = .987654f;
    require(read_career(slot) == expected && companions.unlocks == session.unlocks &&
            companions.indexed_name == session.career.human.name,
            "Windows export lost progress, CPU ratings or equipment order");
    require(read_course_defaults(Installation(destination)).weather == "night",
            "Export replaced the Windows menu daytime with live Championship lighting");
    require(!fs::exists(saves / "track-mask.txt") && !fs::exists(saves / "private.txt") &&
            !fs::exists(destination / "session.json") && !fs::exists(destination / "round-1"),
            "Export copied native metadata or unrelated files");
    const auto resumed = load_championship(profile);
    require(resumed.career == session.career && resumed.revision == 2 && resumed.qualifier == Qualifier::Time &&
            resumed.qualifying_observer == session.qualifying_observer && resumed.qualifying_placement == 17 &&
            resumed.grid.order == session.grid.order && resumed.summary().at("grid") == session.summary().at("grid") &&
            resumed.grid.order.front() == session.career.opponents.size() &&
            resumed.seed == session.seed && resumed.lighting == "cloudy" && resumed.highest_club == 3,
            "Export did not leave the qualified native round intact");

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
    const auto all_tracks = parent.root / "all tracks";
    publish(all_tracks);
    require(import_career_companions(game, all_tracks / "Saved_Data/Savegame_0.sav", 2).unlocks == session.unlocks,
            "Windows signed track mask lost unlock bits");
    // Another player reached Club 3 after this profile was saved. Export the
    // installation awards, not that player's standings or equipped board.
    session.unlocks->track_mask = 3;
    session.unlocks->levels = {false, true, false};
    save_championship(profile, session);
    const auto promoted = parent.root / "shared promotion";
    export_championship(game, root, profile, promoted, {.third = true}, session.revision);
    const auto shared = import_career_companions(game, promoted / "Saved_Data/Savegame_0.sav", 2).unlocks;
    require(shared.track_mask == 7 && shared.levels == std::array{false, true, true} &&
            shared.boards.at(1) == std::pair{std::string("Red"), true} &&
            load_championship(profile).unlocks == session.unlocks,
            "Export dropped a shared promotion, unlocked an unrelated level or rewrote the native profile");
    session.qualifier.reset();
    session.qualifying_placement.reset();
    session.qualifying_observer = {};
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

void relegation_selects_new_difficulty() {
    Workspace parent(fs::temp_directory_path() / "championship-relegation");
    const auto path = parent.root / "profile";
    Championship session;
    session.career.human = {"Alex", "Alex", "Board_1"};
    session.career.human.standings[0] = {0, 2};
    session.career.completed[0] = 2;
    session.highest_club = 3;
    constexpr std::array names{"Ada", "Boris", "Cleo", "Dani", "Erin"};
    for (const auto* name : names) {
        auto& rider = session.career.opponents.emplace_back(name, "Alex", "Board_1");
        rider.standings[0] = {20, 2};
    }
    const Unlocks saved{4, {false, false, true}, {{"Board_1", true}, {"Board_2", false}}};
    session.unlocks = saved;
    save_championship(path, session);

    session = load_championship(path);
    require(session.course() == "data/levels/village/tracks/medium/resource_config.txt",
            "Resume did not return to the last venue for club two");
    session.enter_series(Discipline::Halfpipe);
    require(session.unlocks == saved, "Exhibition enabled a downhill level");
    session.qualify_for_race(Installation(parent.root), Qualifier::Skip, {});
    session.qualifying_placement = 41;
    save_championship(path, session);

    session = load_championship(path);
    require(session.unlocks->levels == std::array{false, true, true} && session.qualifier == Qualifier::Skip,
            "Starting the last race did not enable the selected difficulty");
    const auto round = session.finish_race(std::array<std::size_t, 6>{0, 1, 2, 3, 4, 5});
    require(round.ceremony && round.standing == 6 && session.career.completed[0] == 0,
            "Relegation did not finish the season");
    save_championship(path, session);

    session = load_championship(path);
    require(!session.qualifying_placement, "Relegation left the consumed placement in the profile");
    require(session.course() == "data/levels/alpine/tracks/easy/resource_config.txt" &&
            session.unlocks->levels == std::array{true, true, true} && session.highest_club == 3,
            "Relegation did not retain previous levels and enable the selected difficulty on resume");
    require(session.unlocks->track_mask == saved.track_mask && session.unlocks->boards == saved.boards,
            "Relegation awarded or removed Arcade tracks or boards");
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
    session.reopen_downhill_standings();
    require(session.summary().at("exhibitions").at("air").at("standings") == table,
            "Opening a downhill club changed the saved order of a tied Exhibition");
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
    session.qualify_for_race(Installation(parent.root), Qualifier::Time, {.finished = true, .finish_seconds = 125});
    session.qualifying_placement = 0;
    const auto grid = session.summary().at("grid");
    save_championship(path, session);
    session = load_championship(path);
    require(session.summary().at("grid") == grid && session.grid.results.back().seconds == 0 &&
            session.grid.results.back().finish_seconds == 125, "Resume lost a missed split or its actual finish");
    require(session.qualifying_placement == 0 && !session.fixed_clock,
            "Resume lost zero Time placement or inferred a fixed clock from the mutable seed");
    const auto stored = path / ("round-" + std::to_string(session.revision)) / "session.json";
    auto single_clock = nlohmann::json::parse(std::ifstream(stored));
    single_clock.erase("qualifying_placement");
    for (auto& row : single_clock.at("results")) {
        row["seconds"] = row.at("finish_seconds");
        row.erase("finish_seconds");
    }
    std::ofstream(stored) << single_clock;
    const auto old = load_championship(path);
    require(old.grid.order == session.grid.order && old.grid.results.back().finish_seconds == 125 &&
            !old.fixed_clock && !old.qualifying_placement, "Legacy qualifying time or saved grid changed on load");
    require(session.summary().at("defaulted_file") == "data/levels/alpine/tracks/easy/ai_times_config.txt",
            "Lost the missing opponent settings diagnostic");
    session.finish_race(win);
    save_championship(path, session);
    session = load_championship(path);
    session.qualify_for_race(Installation(parent.root), Qualifier::Skip, {});
    require(session.finish_race(lose).standing == 1 && !session.summary().contains("defaulted_file"),
            "Downhill tie or completed qualifying state changed after resume");
    session.reopen_downhill_standings();
    require(club_ranking(session.career, Discipline::Downhill, session.standings) ==
                std::vector<std::size_t>{0, 1} &&
            session.career.human.standings[0].points == 16 && session.career.opponents[0].standings[0].points == 16,
            "Fresh downhill entry did not put the rival first without changing the tied totals");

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

void classified_heat_awards() {
    const auto profile = [] {
        Championship session;
        session.career.human = {"Alex", "Alex", "Board_1"};
        for (const auto* name : {"Ada", "Boris", "Cleo", "Dani", "Erin"})
            session.career.opponents.emplace_back(name, "Alex", "Board_1");
        session.qualifier = Qualifier::Time;
        return session;
    };
    const auto settle = [](Championship& session, const std::array<RaceResult, 6>& rows) {
        std::array<std::size_t, 6> finish;
        for (std::size_t place = 0; place < finish.size(); ++place)
            finish[place] = session.grid.order[rows[place].lane];
        return session.finish_race(finish);
    };
    const auto classify = [](Championship& session, std::array<RaceResult, 6>& rows, std::size_t human_lane) {
        for (std::size_t lane = 0; lane < rows.size(); ++lane)
            rows[lane].name = session.player(session.grid.order[lane]).name;
        classify_race(rows, human_lane, session.seed);
    };
    {
        auto session = profile();
        session.grid.order = {2, 1, 3, 5, 4, 0};
        session.seed = 65; // B/E 424bc3: the first two mod-10 delays are 0 and 7.
        // Posted Alpine clocks from a full run; two rivals had not reached the finish at cutoff.
        std::array<RaceResult, 6> rows{{
            {{29.79f, 75.24f, 122.79f}, true}, {{40.93f, 84.56f, 134.09f}, true},
            {{40.53f, 90.52f, 0}}, {{33.58f, 84.55f, 140.04f}, true},
            {{43.41f, 86.82f, 0}}, {{39.60f, 81.79f, 135.64f}, true}
        }};
        classify(session, rows, 3);
        constexpr std::array<std::size_t, 6> lanes{0, 1, 5, 3, 2, 4};
        for (std::size_t place = 0; place < lanes.size(); ++place)
            require(rows[place].lane == lanes[place] && rows[place].eligible,
                    "A late rival changed the Alpine heat order or lost eligibility");
        require(rows[4].times == std::array{40.53f, 90.52f, 0x1.24051cp+7f} &&
                rows[5].times == std::array{43.41f, 86.82f, 0x1.2a9eb8p+7f} &&
                rows[4].synthesized == std::array{false, false, true} &&
                rows[5].synthesized == std::array{false, false, true} &&
                !rows[4].crossed && !rows[5].crossed && session.seed == 0x473df8c3u,
                "Alpine cutoff did not preserve the posted splits and x87 finish estimates");
        const auto round = settle(session, rows);
        require(round.place == 4 && round.points == 2 && round.standing == 4 &&
                session.career.human.standings[0].points == 2 &&
                session.player(3).standings[0].points == 1 && session.player(4).standings[0].points == 0,
                "A projected finish did not earn its place's Championship points");
    }
    for (const std::size_t human_lane : {0u, 2u}) {
        auto session = profile();
        session.grid.order = {0, 1, 2, 3, 4, 5};
        std::swap(session.grid.order[human_lane], session.grid.order.back());
        session.seed = 1247; // All three missing-sector draws are zero.
        const std::size_t stopped_lane = human_lane == 0 ? 2 : 0;
        std::array<RaceResult, 6> rows{{
            {}, {{28, 66, 103}, true}, {}, {{28, 66, 106}, true},
            {{28, 66, 110}, true}, {{28, 66, 119}, true}
        }};
        rows[human_lane] = {{25.25f, 60.75f, 100.5f}, true};
        classify(session, rows, human_lane);
        const auto& stopped = rows[stopped_lane == 0 ? 0 : 1];
        require(stopped.lane == stopped_lane && !stopped.crossed && stopped.eligible &&
                stopped.times == std::array{25.25f, 60.75f, 100.5f} &&
                stopped.synthesized == std::array{true, true, true},
                "A stopped rider did not receive an eligible estimate tied with the race leader");
        const auto round = settle(session, rows);
        require(round.place == (human_lane == 0 ? 1 : 2) &&
                round.points == (human_lane == 0 ? 10 : 6) &&
                session.player(session.career.opponents.size()).standings[0].points == round.points &&
                session.career.opponents[stopped_lane].standings[0].points == (human_lane == 0 ? 6 : 10),
                "An exact finish tie did not preserve the grid order for Championship awards");
    }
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

void championship_playlist_draw(const Installation& game, Championship session) {
    // Five simulated Time rivals advance to the US capture's pre-shuffle state.
    session.seed = 0xbf37d87bu;
    session.qualify_for_race(game, Qualifier::Time, {.seconds = 35.25f, .finished = true, .finish_seconds = 36.5f});
    constexpr std::uint32_t before_shuffle = 0x3549ebb6u;
    require(session.grid.order.size() == 6 && session.seed == before_shuffle,
            "Timed qualification did not reach the captured pre-shuffle state");

    const auto advanced = [&](std::size_t slots) {
        auto seed = before_shuffle;
        for (std::size_t slot = 0; slot < slots; ++slot) career_random(seed);
        return seed;
    };
    const auto field_report = [&](const Installation& data, RaceDraw boundary, std::optional<RaceDraw> replay = {}) {
        const auto& rider = session.career.human;
        LiveRide human(data, session.course(), career_character(rider), career_board(rider), session.lighting);
        const RaceField field(data, session, human, replay);
        require(field.draw() == boundary, "Championship field used the wrong pre-route draw");
        return field.report();
    };

    // Use the captured boundary for the stock nine slots in each list, but
    // accept other authored lists in installations supplied to this test.
    std::size_t halfpipe = 0, tracks = 0;
    for (const auto& slot : music_playlist(game, PlaylistUse::race)) {
        halfpipe += slot.halfpipe;
        tracks += slot.tracks;
    }
    const RaceDraw installed_draw{halfpipe == 9 && tracks == 9 ? 0x4c432270u : advanced(halfpipe + tracks), 0};
    const auto installed_report = field_report(game, installed_draw);

    Workspace overlay(fs::temp_directory_path() / "championship-playlist");
    const auto music = overlay.root / "data/music";
    fs::create_directories(music);
    write_new(music / "championship-fixture.adp", "");
    write_new(overlay.root / "data/sound_config.txt", "enable_music = 0;");
    write_new(music / "music_config.txt", R"(
        Music { filename = "data/music/championship-fixture.adp"; halfpipe = 1; tracks = 0; };
        Music { filename = "data/music/championship-fixture.adp"; halfpipe = 1; tracks = 0; };
        Music { filename = "data/music/championship-absent.adp"; halfpipe = 0; tracks = 1; };
        Music { halfpipe = 1; tracks = 0; };
        Music { filename = "data/music/championship-fixture.adp"; halfpipe = 1; tracks = 1; };
        Music { filename = "data/music/championship-fixture.adp"; halfpipe = 0; tracks = 0; };
    )");
    const Installation modded(game.base_root(), {overlay.root});

    // Four Halfpipe slots and two Tracks slots, regardless of audio availability.
    field_report(modded, RaceDraw{advanced(4 + 2), 0});
    require(field_report(modded, installed_draw, installed_draw) == installed_report,
            "An explicit post-shuffle draw changed the grid under another playlist");
    require(session.seed == before_shuffle, "Building a field advanced the saved qualification seed");
}

void championship_runout_skip(const Installation& game, Championship session) {
    Workspace parent(fs::temp_directory_path() / "championship-runout-skip");
    const auto path = parent.root / "profile";
    session.recover_unlocks(game);
    session.enter_series(Discipline::Downhill);
    session.career.human.standings[0].points = 4;
    session.lighting = "night";
    session.fixed_clock = 0;
    save_championship(path, session);
    const auto before = load_championship(path);
    const auto roster = race_grid(before.career);

    // The trick finish posted a mark, but Skip was chosen before rival judging.
    constexpr QualifyingResult posted{.score = 150, .finished = true};
    session.qualify_for_race(game, Qualifier::Skip, posted);
    session.cold_race = true;
    require(session.seed == before.seed, "Skipping trick runout consumed the race launch seed");
    save_championship(path, session);
    const auto resumed = load_championship(path);
    require(resumed.qualifier == Qualifier::Skip && resumed.cold_race && resumed.grid.results.back().score == posted.score,
            "Reopening lost the cold Skip grid or trick runout score");
    require(resumed.seed == before.seed && resumed.career == before.career &&
            resumed.standings == before.standings && resumed.unlocks == before.unlocks &&
            resumed.lighting == before.lighting && resumed.highest_club == before.highest_club,
            "Skipping trick runout changed the profile before the race");

    const auto& player = resumed.career.human;
    LiveRide human(game, resumed.course(), career_character(player), career_board(player), resumed.lighting);
    const RaceField race(game, resumed, human);
    require(roster.size() > 1 && race.size() == roster.size() && race.human_lane() == 0,
            "Reopened race did not start the human ahead of the unjudged rivals");
    for (std::size_t lane = 1; lane < race.size(); ++lane)
        require(race.player(lane) == before.player(roster[lane - 1]),
                "Reopened race reordered the unjudged rivals");
}

void canyon_speaker_phase(const Installation& game) {
    if (game_edition(game) != "Boarder Zone") return;

    // Stock US Canyon Run Day, after Time qualification. Rider IDs are
    // assigned here in CPU grid order; the local rider qualified third.
    Championship session;
    session.career.human = {"Player", "Akiko", "Board_1"};
    session.career.opponents = {
        {"Tapani Polm", "Bulk_27", "Board_2", {}, 1.f},
        {"Simon Glende", "Bulk_29", "Board_5", {}, .5f},
        {"Joe Svirkia", "Vincent", "Board_1"},
        {"Dean Tucknee", "Bulk_26", "Board_4"},
        {"Otto Ditmer", "Bulk_19", "Board_3"}
    };
    session.qualifier = Qualifier::Time;
    session.grid.order = {0, 1, 5, 2, 3, 4};

    const auto after_contact = [&](unsigned phase) {
        const auto& human = session.career.human;
        LiveRide ride(game, session.course(), career_character(human), career_board(human), session.lighting);
        RaceField field(game, session, ride, RaceDraw{.seed = 0xfde1eed2u, .last_unranked = 0,
                                                      .sound_phase = phase, .sound_indices = {},
                                                      .speech_clock = SpeechClock::steady});
        for (unsigned tick = 0; tick < 1289; ++tick) field.step_live({}, false);
        require(field.random_state() == 0x9137e4a2u,
                "Canyon Run's CRT stream diverged before the material landing observation");
        field.step_live({}, false);
        return field.random_state();
    };

    // With the legacy synchronized index, the warm observer does not
    // dispatch on update 1290. A cold observer spends an extra voice draw then.
    auto expected = after_contact(1);
    require(expected == 0x818aeeb1u, "Warm Canyon Run spent an extra CRT draw on the material landing");
    career_random(expected);
    require(after_contact(0) == expected, "A cold observer missed the Canyon Run landing's CRT draw");
}

void speaker_clock_retry(RaceField& race) {
    const auto launch = race.draw();
    const auto landing_at_two_seconds = [&](SpeechClock clock, const char* failure) {
        require(race.draw().speech_clock == clock, "Grid draw did not retain its speaker clock");
        // The material observer runs before movement. After 199 moves its
        // next turn is exactly two seconds, still in the start countdown.
        for (int i = 0; i < 199; ++i) race.step_live({}, false, {}, std::nullopt);
        constexpr RideAudioUpdate landing{.hard_landing_speech = true};
        for (std::size_t lane = 0; lane < race.size(); ++lane) {
            if (!race.active(lane)) continue;
            auto expected = race.random_state();
            if (clock == SpeechClock::reference) career_random(expected);
            race.rider(lane).field_material_voice(landing);
            require(race.random_state() == expected, failure);
        }
    };
    landing_at_two_seconds(SpeechClock::reference, "New race suppressed the boundary landing");

    auto legacy = launch;
    legacy.sound_indices = {};
    legacy.speech_clock = SpeechClock::steady;
    race.restart(legacy);
    landing_at_two_seconds(SpeechClock::steady, "Legacy draw admitted the boundary landing");
    race.restart_after_review(7);
    landing_at_two_seconds(SpeechClock::steady, "Review retry changed the legacy landing cooldown");
    race.restart();
    landing_at_two_seconds(SpeechClock::steady, "Live retry changed the legacy landing cooldown");

    race.restart(launch);
    landing_at_two_seconds(SpeechClock::reference, "Restoring the new draw kept the legacy landing cooldown");
    race.restart(launch);
}

void review_awards(const Installation& game, Championship session, bool snowy) {
    session.lighting = snowy ? "cloudy" : "day";
    session.fixed_clock = 37;
    session.skip_qualification(game);
    const auto clock = championship_load_seed(session).value();
    const auto& player = session.career.human;
    std::optional<SnowField> origin;
    LiveRide human(game, session.course(), career_character(player), career_board(player), session.lighting,
                   false, RaceDistance::Full, false, RideLoad{clock, &origin});
    const ChampionshipMusic music{music_playlist(game, PlaylistUse::race), human.seed_after_placement()};
    const RaceDraw draw{.seed = music.route_seed(), .last_unranked = 0, .load_seed = clock};
    RaceField race(game, session, human, draw, &origin);

    // Retire between Paints. The next Paint still owns the box filled at
    // load, but its replacements draw after placement, routes and judging.
    auto weather = SnowField::race_weather(game, session.course(), human.weather(), human.terrain());
    require(weather.has_value() == snowy, "Unexpected Canyon Run weather for the review");
    auto load_seed = clock;
    if (weather) weather->fill_origin(load_seed);
    race.step_live({}, false, {}, std::nullopt);
    race.end_round(RaceField::End::scored);
    const auto judged = race.random_state();
    const auto rows = race.results();
    require(rows.size() == 6 && !rows.back().eligible && rows.back().lane == race.human_lane(),
            "Retirement did not classify the installed grid");
    const std::vector<RaceResult> classified(rows.begin(), rows.end());
    std::array<std::size_t, 6> order;
    for (std::size_t i = 0; i < order.size(); ++i)
        order[i] = session.grid.order[classified[i].lane];

    auto exit_seed = judged;
    const auto& pose = race.review_camera().pose;
    const auto paint = [&](glm::vec3 offset, unsigned cycles, float rate) {
        const auto eye = pose.eye + offset;
        if (weather) weather->paint_race(eye, pose.forward, cycles, exit_seed, rate);
        race.paint_review_snow(eye, pose.forward, cycles, rate);
        require(race.random_state() == exit_seed, "Review snow diverged from the retained field stream");
    };
    paint({0, 0, 0}, 1, 1.f);
    const auto before_pause = exit_seed;
    paint({0, 6, 0}, 0, 0.f);
    require((exit_seed != before_pause) == snowy, "Paused camera move did not recycle the snow box");
    const auto before_reverse = exit_seed;
    paint({5, 6, 0}, 16, -2.f);
    require((exit_seed != before_reverse) == snowy, "Reverse playback did not recycle raised flakes");
    paint({5, 6, 0}, 8, 0.f);
    paint({10, 12, 0}, 3, .5f);

    require(race.results().size() == classified.size(), "Review lost the classified heat");
    for (std::size_t i = 0; i < classified.size(); ++i) {
        const auto& old = classified[i];
        const auto& row = race.results()[i];
        require(row.lane == old.lane && row.times == old.times && row.eligible == old.eligible &&
                row.crossed == old.crossed && row.synthesized == old.synthesized,
                "Review changed an already judged result");
    }

    auto expected = session;
    expected.seed = exit_seed;
    expected.finish_race(order);
    if (snowy) {
        auto immediate = session;
        immediate.seed = judged;
        immediate.finish_race(order);
        require(expected.career != immediate.career, "Review did not distinguish the simulated heat prizes");
    }
    const auto round = race.commit(session);
    require(round.place == 6 && round.points == 0 && !session.qualifier && !session.cold_race,
            "Review exit failed to settle the retired race");
    reject([&] { race.commit(session); });
    Workspace parent(fs::temp_directory_path() / "championship-review-awards");
    const auto path = parent.root / "profile";
    save_championship(path, session);
    const auto saved = load_championship(path);
    require(saved.career == expected.career && saved.standings == expected.standings &&
            saved.seed == expected.seed && saved.lighting == expected.lighting,
            "Saved heat prizes or next course lighting did not use the review exit stream");
}

void installed(const char* root) {
    const Installation game(root);
    canyon_speaker_phase(game);
    Championship session;
    session.career = create_career(game, "Test rider", "data/characters/akiko/plrcnf.txt",
                                   "data/boards/board_1/boardcnf.txt", session.seed);
    championship_playlist_draw(game, session);
    championship_runout_skip(game, session);
    review_awards(game, session, true);
    review_awards(game, session, false);
    session.qualify_for_race(game, Qualifier::Skip, {});
    LiveRide human(game, session.course(), career_character(session.career.human), career_board(session.career.human), "night");
    RaceField race(game, session, human);
    speaker_clock_retry(race);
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
    const auto launch = race.draw();
    race.restart_after_review(7);
    require(race.draw().seed != launch.seed, "A live restart rewound the field random stream");
    require(race.draw().sound_phase == 3, "Retry lost the speaker phase after 950 live and seven review updates");

    const glm::vec3 replay_velocity{1.25f, -7.f, -22.5f};
    auto review_history = race.draw().observer;
    require(review_history.next < review_history.samples.size(), "Live retry lost the full observer velocity ring");
    review_history.samples[review_history.next] = replay_velocity;
    review_history.next = (review_history.next + 1) % review_history.samples.size();
    race.review_camera().observe_velocity(replay_velocity);
    race.restart_after_review(1);
    require(race.draw().observer == review_history, "Retry did not retain the rider-view replay velocity");
    race.restart_after_review(7); // Spectator dispatches advance sound but supply no velocity.
    require(race.draw().observer == review_history, "Spectator-only review changed the retained observer history");

    auto recorded = race.draw();
    recorded.observer = launch.observer;
    recorded.sound_indices = {2, 0, 3, 1, 2, 3};
    race.restart(recorded);
    race.restart();
    require(race.draw().observer == recorded.observer,
            "Recorded restart did not replace the live review observer history");
    require(race.draw().sound_indices == recorded.sound_indices,
            "Live retry did not retain the replay's spatial phase layout");
    race.restart(launch);
    require(race.sound_phase() == launch.sound_phase && first() == original,
            "Replaying the same grid draw changed the speaker phase, rival paths, or input state");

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
    classified_heat_awards();
    standings_round_trip();
    repeated_name_snapshot();
    storage();
    relegation_selects_new_difficulty();
    copy_profile();
    invalid_launch_words();
    cold_race_profile();
    legacy_native_literals();
    windows_export();
    for (int i = 1; i < argc; ++i) installed(argv[i]);
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
