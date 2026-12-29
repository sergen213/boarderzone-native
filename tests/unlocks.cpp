#include "installation.hpp"
#include "roster_items.hpp"
#include "save_data.hpp"
#include "unlocks.hpp"
#include "workspace.hpp"

#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace {
using namespace boarder;

void require(bool ok, const char* problem) {
    if (!ok) throw std::logic_error(problem);
}

void reject(auto action, const char* problem) {
    try { action(); } catch (const std::runtime_error&) { return; }
    throw std::logic_error(problem);
}

std::ofstream file(const fs::path& path) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out.exceptions(std::ios::failbit | std::ios::badbit);
    return out;
}

void synthetic() {
    Workspace fixture(fs::temp_directory_path() / "boarder-unlocks");
    const auto& root = fixture.root;
    const auto data = root / "Data/Boards";
    {
        auto roster = file(data / "board_types.txt");
        for (auto id : {"red", "blue", "green", "gold", "silver"}) {
            const auto config = std::string("Data/Boards/") + id + "/boardcnf.txt";
            file(root / config);
            roster << "board {board_config_file=\"" << config << "\";};\n";
        }
    }
    file(data / "Available_Boards.txt") << R"({"Silver",1})";
    const Installation stock(root);
    const auto initial = read_course_defaults(stock);
    require(initial.environment == "alpine" && initial.difficulty == "easy" && initial.weather == "day",
            "Wrong initial course without Defaults.txt");
    require(initial.ghosts == 7 && !initial.lock_ghosts && !initial.guide,
            "A fresh Time Attack must select only the first three replays");
    const auto fresh = read_unlocks(stock);
    require(track_available(fresh, "easy") && track_available(fresh, "medium") && !track_available(fresh, "hard"),
            "Track buttons incorrectly depend on club level items");
    require(fresh == Unlocks{3, {true, false, false}, {{"Red", true}, {"Blue", true}, {"Green", true},
                                                       {"Gold", true}, {"Silver", false}}},
            "Used a Data availability file instead of the board roster");

    const auto saved = root / "Saved_Data";
    const auto defaults = saved / "Defaults.txt";
    const auto levels = saved / "Available_Levels.txt";
    const auto boards = saved / "Available_Boards.txt";
    file(defaults) << "default_level=\"ID_TRACK_SELECTION_TRACK_2\";\r\n"
                      "default_weather=\"night\";\r\ndefault_track=3;\r\n";
    const Installation partial(root);
    const auto choice = read_course_defaults(partial);
    require(choice.environment == "alpine" && choice.difficulty == "medium" && choice.weather == "day" &&
            choice.ghosts == 7 && !choice.lock_ghosts && !choice.guide &&
            read_unlocks(partial) == fresh, "Partial Defaults reset the mask or used unrelated keys");
    file(defaults) << "DEFAULT_ENVIRONMENT=\"ID_ENVIRONMENT_SELECTION_ENVIRONMENT_3\";\r\n"
                      "default_level=\"ID_TRACK_SELECTION_TRACK_3\";\r\n"
                      "default_hall_of_fame_track=\"ID_HALL_OF_FAME_TRACK_SELECTION_TRACK_4\";\r\n"
                      "default_daytime=\"ID_DAYTIME_SELECTION_SUNSET\";\r\navailable_tracks=1;";
    const auto selected_course = read_course_defaults(partial);
    require(selected_course.environment == "village" && selected_course.difficulty == "hard" &&
            selected_course.weather == "sunset" && selected_course.hall_track == 4 && !track_available(read_unlocks(partial), "hard"),
            "Saved menu selection and availability must be independent");
    file(defaults) << "default_environment=\"ID_ENVIRONMENT_SELECTION_ENVIRONMENT_2\";"
                      "default_daytime=\"ID_DAYTIME_SELECTION_CLOUDY\";";
    const auto forest = read_course_defaults(partial);
    require(forest.environment == "forest" && forest.difficulty == "easy" && forest.weather == "cloudy",
            "Wrong forest or cloudy selector");
    file(defaults) << "default_daytime=\"ID_DAYTIME_SELECTION_NIGHT\";default_stance=\"ID_STANCE_SELECTION_GOOFY\";";
    const auto night = read_course_defaults(partial);
    require(night.weather == "night" && night.goofy && !initial.goofy, "Lost Night or stance selector");
    file(defaults) << "default_character=\"Keith\";default_board=\"Board_3\";";
    const auto equipment = read_course_defaults(partial);
    require(equipment.character == "Keith" && equipment.board == "Board_3" &&
            initial.character == "Akiko" && initial.board == "Board_1", "Wrong player creation equipment");
    for (auto invalid : {"default_environment=\"ID_ENVIRONMENT_SELECTION_ENVIRONMENT_0\";",
                         "default_environment=\"Forest\";",
                         "default_hall_of_fame_track=\"ID_HALL_OF_FAME_TRACK_SELECTION_TRACK_5\";",
                         "default_hall_of_fame_track=\"ID_HALL_OF_FAME_TRACK_SELECTION_TRACK_1_EXTRA\";",
                         "default_board=Board_3;", "default_character=\"\";", "default_character=\"   \";",
                         "default_board=\"..\";", "default_character=\"Data/Keith\";", "default_board=\"C:deck\";",
                         "default_board=\"..\\deck\";", "default_character=\"Mike\" \"Keith\";",
                         "default_board=\"Board\t1\";", "default_character=\"Mi\r\nke\";",
                         "default_character=\"Mike\";DEFAULT_CHARACTER=\"Keith\";",
                         "default_board=\"Board_1\";DEFAULT_BOARD=\"Board_3\";",
                         "default_level=\"ID_TRACK_SELECTION_TRACK_4\";", "default_level=\"Medium\";", "default_level=2;",
                         "default_daytime=\"night\";", "default_daytime=\"ID_DAYTIME_SELECTION_DAWN\";",
                         "default_stance=\"ID_STANCE_SELECTION_REGULAR_EXTRA\";",
                         "default_level=\"ID_TRACK_SELECTION_TRACK_1\";DEFAULT_LEVEL=\"ID_TRACK_SELECTION_TRACK_2\";"}) {
        file(defaults) << invalid;
        reject([&] { read_course_defaults(partial); }, "Accepted invalid course button");
    }
    file(defaults) << "other = \"example\";\r\navailable_tracks\t= 4;\r\n";
    auto expected = fresh;
    expected.track_mask = 4;
    require(read_unlocks(Installation(root)) == expected, "Defaults changed independent item flags");
    require(!track_available(expected, "easy") && !track_available(expected, "medium") &&
            track_available(expected, "hard") && !track_available(expected, "unknown"),
            "A non-prefix track mask enabled the wrong buttons");
    file(levels) << R"({"Hard",0,"Easy",0,"Medium",1})";
    file(boards) << R"({"silver",0,"RED",1})";
    const Installation game(root);
    auto custom = read_unlocks(game);
    require(custom == Unlocks{4, {false, false, true}, {{"Silver", false}, {"Red", true}}},
            "Lost the saved order or used labels instead of level positions");
    std::string selected = "data/boards/blue/boardcnf.txt";
    require(first_board_config(game) == "data/boards/red/boardcnf.txt", "Save order changed the engine's first board");
    require(race_boards(game, selected) == std::vector<std::string>{"Silver", "Red"} && selected == "Blue",
            "CPU list incorrectly restricted the chosen board or skipped a locked item");
    selected = "Blue";
    reject([&] { race_boards(game, selected); }, "Accepted a board ID instead of its config path");
    promote_unlocks(custom, 2);
    require(custom == Unlocks{7, {false, true, true}, {{"Silver", true}, {"Red", true}}},
            "Promotion reset prior grants, filled a missing level or extended a short list");

    Workspace source(fs::temp_directory_path() / "boarder-import");
    const auto companions = source.root / "sAvEd_DaTa";
    const auto slot = companions / "Savegame_7.sav";
    const auto decks = companions / "AVAILABLE_boards.TXT";
    file(decks) << R"({"gold",1,"BLUE",0,"silver",1})";
    file(companions / "available_LEVELS.txt") << R"({"Easy",1,"Medium",0,"Hard",0})";
    const auto imported = import_career_companions(game, slot, 2);
    require(!imported.indexed_name &&
            imported.unlocks == Unlocks{4, {true, true, false}, {{"Gold", true}, {"Blue", false}, {"Silver", true}}},
            "Import lost external board order, current level or installed track-mask fallback");
    file(companions / "DEFAULTS.txt") << "available_tracks=+5;";
    const auto index = companions / "saved_PLAYERS.txt";
    file(index) << "005 {\"12\",\"Another\",\"7\",\"No\xebl\"}";
    const auto mapped = import_career_companions(game, slot, 1);
    require(mapped.unlocks.track_mask == 5 && mapped.indexed_name == "Noël",
            "Ignored external saved track mask or matched index by position");
    require(!import_career_companions(game, companions / "Savegame_2.sav", 1).indexed_name,
            "Unlisted slot received another player's name");
    file(companions / "Saved_Players.txt") << "005 {}";
    reject([&] { import_career_companions(game, slot, 1); }, "Accepted ambiguous player indexes");
    fs::remove(companions / "Saved_Players.txt");
    fs::rename(index, source.root / "Saved_Players.txt");
    fs::create_symlink(source.root / "Saved_Players.txt", index);
    reject([&] { import_career_companions(game, slot, 1); }, "Followed a linked player index");
    fs::remove(index);
    file(source.root / "Defaults.txt") << "available_tracks=0;";
    file(source.root / "track-mask.txt") << "0\n";
    const auto loose = import_career_companions(game, source.root / "Savegame_7.sav", 3);
    require(!loose.indexed_name && loose.unlocks == read_unlocks(game),
            "A loose save read unrelated companion files");
    file(companions / "available_boards.txt") << R"({"Red",1})";
    reject([&] { import_career_companions(game, slot, 2); }, "Ambiguous external board lists accepted");
    fs::remove(companions / "available_boards.txt");
    file(decks) << R"({"Unknown",1})";
    reject([&] { import_career_companions(game, slot, 2); }, "Imported an unavailable board");
    fs::remove(decks);
    fs::create_symlink(boards, decks);
    reject([&] { import_career_companions(game, slot, 2); }, "Followed a linked board list");

    for (auto invalid : {"available_tracks=2.5;", "available_tracks=-2147483649;",
                         "available_tracks=2147483648;", "available_tracks=+-1;",
                         "available_tracks=2;AVAILABLE_TRACKS=1;"}) {
        file(defaults) << invalid;
        reject([&] { read_unlocks(game); }, "Accepted invalid Defaults");
    }
    file(defaults) << "available_tracks=3;";
    file(levels) << R"({"Easy",1,"Medium",1})";
    reject([&] { read_unlocks(game); }, "Accepted incomplete levels");
    file(levels) << R"({"Easy",1,"Medium",0,"Hard",0})";
    for (auto invalid : {"{}", R"({"Pink",1})", R"({"Gold",1,"gold",0})", R"({"Red",2})"}) {
        file(boards) << invalid;
        reject([&] { read_unlocks(game); }, "Accepted invalid board availability");
    }
}

void original_board_order() {
    Workspace scratch(fs::temp_directory_path() / "boarder-board-order");
    const auto folder = scratch.root / "data/boards";
    {
        auto list = file(folder / "board_types.txt");
        for (const auto* id : {"custom_b", "board_13", "board_3", "board_1", "custom_a", "board_4", "board_2"}) {
            file(folder / id / "boardcnf.txt");
            list << "board { board_config_file=\"data/boards/" << id << "/boardcnf.txt\"; };\n";
        }
    }
    const Installation game(scratch.root);
    const auto state = read_unlocks(game);
    require(state.boards == decltype(state.boards){{"Board_1", true}, {"Board_2", true}, {"Board_3", true},
            {"Board_4", true}, {"Board_13", false}, {"Custom_b", false}, {"Custom_a", false}},
            "Catalog enumeration changed original grants or reordered custom boards");
    std::string selected = "data/boards/board_13/boardcnf.txt";
    const auto cpu = race_boards(game, selected);
    require(first_board_config(game) == "data/boards/custom_b/boardcnf.txt", "Menu sorting replaced a modded first board");
    require(selected == "Board_13" && cpu[0] == "Board_1" && cpu[4] == selected,
            "Board ordering changed selection or AI assignment");
}

void attack_defaults() {
    Workspace fixture(fs::temp_directory_path() / "boarder-attack-defaults");
    const auto defaults = fixture.root / "Saved_Data/Defaults.txt";
    file(defaults) << "ATTACK_PLAYERS = -11;\r\nattack_plrs_locked = 1;\r\nguide = 0;\r\n";
    const Installation game(fixture.root);
    const auto locked = read_course_defaults(game);
    require(locked.ghosts == 21 && locked.lock_ghosts && !locked.guide,
            "Time Attack must unpack the low five bits independently of the guide");
    file(defaults) << "attack_players=-2147483648;attack_plrs_locked=0;GUIDE=1;";
    const auto guide = read_course_defaults(game);
    require(guide.ghosts == 0 && !guide.lock_ghosts && guide.guide, "Guide-only race must be valid");
    file(defaults) << "attack_players=+2147483647;guide=1;";
    const auto all = read_course_defaults(game);
    require(all.ghosts == 31 && !all.lock_ghosts && all.guide, "All five ghosts can race alongside the guide");
    for (auto invalid : {"attack_players=2147483648;", "attack_players=-2147483649;", "attack_players=+-1;",
                         "attack_players=1.5;", "attack_players=\"7\";", "attack_players=1;ATTACK_PLAYERS=2;",
                         "attack_plrs_locked=2;", "attack_plrs_locked=\"0\";", "guide=-1;", "guide=true;",
                         "guide=0;GUIDE=1;"}) {
        file(defaults) << invalid;
        reject([&] { read_course_defaults(game); }, "Accepted invalid Time Attack defaults");
    }
}

void promotions() {
    Unlocks state;
    for (int i = 0; i < 11; ++i) state.boards.emplace_back("Deck" + std::to_string(i), i == 8);
    promote_unlocks(state, 2);
    for (std::size_t i = 0; i < state.boards.size(); ++i)
        require(state.boards[i].second == (i < 7 || i == 8), "Wrong intermediate board grants");
    require(state.levels == std::array{true, true, false} && state.track_mask == 3, "Wrong club 2 tracks");
    promote_unlocks(state, 3);
    require(state.track_mask == 7 && state.levels == std::array{true, true, true}, "Hard did not unlock");
    for (std::size_t i = 0; i < state.boards.size(); ++i)
        require(state.boards[i].second == (i < 10), "Granted a board beyond the club 3 prefix");
    const auto all = state;
    promote_unlocks(state, 2);
    reject([&] { promote_unlocks(state, 4); }, "Granted an invalid club");
    require(state == all, "Re-promotion revoked previous grants");
}

void persistence() {
    Workspace fixture(fs::temp_directory_path() / "boarder-unlock-save");
    const auto saved = fixture.root / "Saved_Data";
    fs::create_directory(saved);
    const Unlocks custom{5, {false, true, false}, {{"Bleu", false}, {"Doré", true}}};
    write_unlocks(saved, custom);
    require(load_unlocks(saved) == custom, "Unlock generation did not round-trip");
    const auto levels = inspect_save_data(saved / "Available_Levels.txt").at("entries");
    require(levels.at(0).at("id") == "Easy" && levels.at(1).at("id") == "Medium" && levels.at(2).at("id") == "Hard",
            "Wrote incorrect game level IDs");
    auto changed = custom;
    promote_unlocks(changed, 3);
    reject([&] { write_unlocks(saved, changed); }, "Overwrote an existing generation");
    require(load_unlocks(saved) == custom, "Failed write changed a published generation");
    for (auto name : {"Available_Boards.txt", "Available_Levels.txt", "track-mask.txt"}) {
        const auto path = saved / name;
        const auto original = fixture.root / name;
        fs::rename(path, original);
        reject([&] { load_unlocks(saved); }, "Missing generation file silently restored defaults");
        fs::create_symlink(original, path);
        reject([&] { load_unlocks(saved); }, "Followed a symlink while loading unlocks");
        fs::remove(path);
        fs::rename(original, path);
    }
    file(saved / "track-mask.txt") << "5\n7\n";
    reject([&] { load_unlocks(saved); }, "Ignored trailing track mask data");
}

void windows_persistence() {
    Workspace fixture(fs::temp_directory_path() / "boarder-windows-unlocks");
    const auto saved = fixture.root / "Saved_Data";
    fs::create_directory(saved);
    file(fixture.root / "Data/Boards/board_types.txt")
        << R"(board {board_config_file="Data/Boards/red/boardcnf.txt";};
              board {board_config_file="Data/Boards/blue/boardcnf.txt";};)";
    file(fixture.root / "Data/Boards/red/boardcnf.txt");
    file(fixture.root / "Data/Boards/blue/boardcnf.txt");
    const Unlocks custom{0x80000005u, {false, true, false}, {{"Blue", false}, {"Red", true}}};
    const CourseDefaults choices{"forest", "medium", "sunset", true, 21, true, true, 4, "Jean-Luc O'Neil", "Blue"};
    auto invalid = choices;
    invalid.ghosts = 32;
    reject([&] { write_windows_unlocks(saved, custom, invalid); }, "Export truncated a ghost mask");
    for (auto field : {&CourseDefaults::character, &CourseDefaults::board}) {
        invalid = choices;
        for (auto id : {"", "  ", ".", "..", "../deck", "Data\\Mike", "D:board", "Bad\"Item", "X\tY", "X\x7f",
                        "Mike\";\r\navailable_tracks=7;\r\nother=\"X"}) {
            invalid.*field = id;
            reject([&] { write_windows_unlocks(saved, custom, invalid); }, "Export accepted an unsafe roster item");
        }
        (invalid.*field).assign("X\0Y", 3);
        reject([&] { write_windows_unlocks(saved, custom, invalid); }, "Export accepted an embedded NUL");
    }
    require(fs::is_empty(saved), "Invalid choices left partial Windows companions");
    file(saved / "Savegame_0.sav");
    reject([&] { write_windows_unlocks(saved, custom, choices); }, "Export modified an existing save folder");
    fs::remove(saved / "Savegame_0.sav");
    write_windows_unlocks(saved, custom, choices);
    const Installation game(fixture.root);
    require(!fs::exists(saved / "track-mask.txt") && read_unlocks(game) == custom,
            "Windows companions lost board order, level flags or the independent track mask");
    require(track_available(custom, "easy") && !track_available(custom, "medium") && track_available(custom, "hard"),
            "A signed Windows mask changed the track buttons");
    const auto menu = read_course_defaults(game);
    require(menu.character == choices.character && menu.board == "Blue",
            "Windows export changed a custom rider ID or replaced a locked board");
    require(menu.environment == "forest" && menu.difficulty == "medium" && menu.weather == "sunset" &&
            menu.goofy && menu.ghosts == 21 && menu.lock_ghosts && menu.guide && menu.hall_track == 4,
            "Windows export lost course or replay choices, or changed a locked selection");
}

void installed(const Installation& game) {
    const auto state = read_unlocks(game);
    require(state.track_mask == 3 && state.levels == std::array{true, false, false},
            "Wrong installed track mask or level availability");
    const auto defaults = read_course_defaults(game);
    require(defaults.character == "Akiko" && defaults.board == "Board_1" && defaults.difficulty == "easy",
            "Wrong installed menu selection");
    constexpr std::array ids{1, 2, 3, 4, 5, 8, 10, 11, 12, 13};
    require(state.boards.size() == ids.size(), "Wrong installed board count");
    for (std::size_t i = 0; i < ids.size(); ++i)
        require(state.boards[i] == std::pair{"Board_" + std::to_string(ids[i]), i < 4},
                "Unexpected stock menu order or availability");
}
} // namespace

int main(int argc, char** argv) try {
    synthetic();
    original_board_order();
    attack_defaults();
    promotions();
    persistence();
    windows_persistence();
    for (int i = 1; i < argc; ++i) installed(Installation(argv[i]));
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
