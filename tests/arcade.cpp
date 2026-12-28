#include "arcade.hpp"
#include "race_field.hpp"
#include "rival_routes.hpp"
#include "workspace.hpp"
#include <array>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace {
using namespace boarder;
constexpr auto easy = "data/levels/village/tracks/easy/resource_config.txt";
constexpr auto unrated = "data/levels/village/tracks/medium/resource_config.txt";
constexpr auto ratings_file = "data/levels/village/tracks/easy/ai_ratings.txt";
constexpr auto board = "data/boards/board_13/boardcnf.txt";

void expect(const CareerPlayer& rider, std::string_view name, std::string_view character,
            std::string_view deck, float rating) {
    if (rider.name != name || rider.character != character || rider.board != deck || rider.rating != rating)
        throw std::logic_error("Wrong Arcade assignment for " + std::string(character));
}

void synthetic() {
    Workspace fixture(fs::temp_directory_path() / "boarder-arcade");
    const auto file = [&](const fs::path& relative) {
        const auto path = fixture.root / relative;
        fs::create_directories(path.parent_path());
        std::ofstream out(path);
        out.exceptions(std::ios::failbit | std::ios::badbit);
        return out;
    };
    file("boarderzone-edition.txt") << "Boarder Zone\n";
    file(easy);
    file(unrated);
    file(ratings_file)
        << "player_0=.875;player_1=.625;player_3=.5;player_4=.125;player_5=0;";
    for (std::string character : {"akiko", "keith", "vincent", "karl", "ulrika", "mike"})
        file("data/characters/" + character + "/plrcnf.txt");
    {
        auto types = file("data/boards/board_types.txt");
        for (int i : {1, 2, 3, 4, 5, 8, 13}) {
            const auto config = "data/boards/board_" + std::to_string(i) + "/boardcnf.txt";
            file(config);
            types << "board {board_config_file=\"" << config << "\";};\n";
        }
    }
    constexpr auto order = "Saved_Data/Available_Boards.txt";
    constexpr auto player = "Saved_Data/Arcade_Player.txt";
    file(order) << R"({"Board_8",0,"Board_5",1,"Board_4",0,"Board_3",1,"Board_2",0,"Board_1",1})";
    const auto fresh = arcade_race(Installation(fixture.root), easy, "data/characters/karl/plrcnf.txt", board, 73);
    expect(fresh.human, "Player", "Karl", "Board_13", 0);

    file(player) << "\"Zo\xeb\"\r\n";
    const Installation game(fixture.root);
    const auto race = arcade_race(game, easy, "Data\\Characters\\Karl\\PlrCnf.txt", board, 73);
    expect(race.human, "Zoë", "Karl", "Board_13", 0);
    const auto session = arcade_race(game, easy, "data/characters/karl/plrcnf.txt", board, 73, "Éric");
    expect(session.human, "Éric", "Karl", "Board_13", 0);
    const auto& cpu = race.opponents;
    if (cpu.size() != 5) throw std::logic_error("Arcade did not exclude exactly the selected rider");
    expect(cpu[0], "Akiko", "Akiko", "Board_8", .875f);
    expect(cpu[1], "Craig", "Keith", "Board_5", .625f);
    expect(cpu[2], "Vincent", "Vincent", "Board_4", 1);
    expect(cpu[3], "Ulrika", "Ulrika", "Board_2", .125f);
    expect(cpu[4], "Mike", "Mike", "Board_1", .875f);

    file(player) << R"("Craig")";
    const auto alias = arcade_race(game, easy, "data/characters/karl/plrcnf.txt", board, 73);
    expect(alias.human, "Craig", "Karl", "Board_13", 0);
    expect(alias.opponents[1], "Craig", "Keith", "Board_5", .625f);

    file("boarderzone-edition.txt") << "Supreme Snowboarding\n";
    const auto european = arcade_race(Installation(fixture.root), easy, "data/characters/karl/plrcnf.txt", board, 73);
    expect(european.opponents[1], "Keith", "Keith", "Board_5", .625f);

    const auto missing_ratings = arcade_race(game, unrated, "data/characters/karl/plrcnf.txt", board, 73);
    if (missing_ratings.opponents.size() != cpu.size())
        throw std::logic_error("A missing ratings file changed the Arcade roster");
    for (const auto& rival : missing_ratings.opponents)
        if (rival.rating != 1.f) throw std::logic_error("Arcade did not default an unrated course to 1.0");

    file(player) << R"("")";
    file(order) << R"({"Board_5",0,"Board_1",0,"Board_8",0})";
    const auto shorter = arcade_race(game, easy, "data/characters/keith/plrcnf.txt", board, 73);
    expect(shorter.human, "Keith", "Keith", "Board_13", 0);
    if (shorter.opponents.size() != 2) throw std::logic_error("Arcade recycled a short board list");
    expect(shorter.opponents[0], "Akiko", "Akiko", "Board_5", .875f);
    expect(shorter.opponents[1], "Vincent", "Vincent", "Board_8", 1);

    file(player);
    if (solo_rider_name(game, CourseMode::Downhill, "Keith") != "Player")
        throw std::logic_error("An unreadable Arcade name is not a valid empty name");
    fs::remove(fixture.root / player);
    if (solo_rider_name(game, CourseMode::Downhill, "Keith") != "Player")
        throw std::logic_error("A missing cached name file must not prevent a Time Attack start");
}

void classification() {
    // A real winner, a fast partial run requiring a fresh finish draw,
    // a human in mid-grid, two unfinished rivals and a second real finisher.
    std::array<RaceResult, 6> rows{{
        {{28, 59, 92}, true}, {{5, 21, 0}}, {{20, 60, 90}, true}, {}, {{8, 0, 0}}, {{5, 15, 61}, true}
    }};
    std::uint32_t seed = 1;
    rows[2].name = "Local";
    classify_race(rows, 2, seed);
    constexpr std::array<std::size_t, 6> lanes{5, 2, 4, 0, 1, 3};
    for (std::size_t i = 0; i < rows.size(); ++i)
        if (rows[i].lane != lanes[i] || !rows[i].eligible)
            throw std::logic_error("Final order lost a real finisher or reordered a tie");
    if (rows[0].times != std::array{5.f, 15.f, 61.f} || rows[0].synthesized[2] ||
        rows[2].times != std::array{8.f, 52.f, 90.f} || rows[2].crossed ||
        rows[2].synthesized != std::array{false, true, true} ||
        rows[4].times != std::array{5.f, 21.f, 97.f} || rows[4].synthesized != std::array{false, false, true} ||
        rows[5].times != std::array{24.f, 64.f, 103.f} || seed != 0x2cd60a1eu)
        throw std::logic_error("Final clocks did not preserve real sectors or consume one draw per missing clock and correction");

    std::array<RaceResult, 5> invalid{{
        {{0, 11, 30}, true}, {{1, 5, 12}, true}, {{1, 7, 10}, true}, {{1, 6, 15}, true}, {{1, 7, 22}, true}
    }};
    invalid[2].name = "Local";
    classify_race(invalid, 2, seed);
    if (invalid[0].lane != 3 || invalid[1].lane != 4 || invalid[2].lane != 0 || invalid[3].lane != 1 ||
        invalid[4].lane != 2 || invalid[2].eligible || invalid[3].eligible || invalid[4].eligible ||
        invalid[2].times[0] != 0 || seed != 0x2cd60a1eu)
        throw std::logic_error("Ineligible crossings were synthesized or displaced an incumbent");

    std::array<RaceResult, 2> stopped{{{{10, 0, 0}}, {}}};
    seed = 1;
    stopped[0].name = "Local";
    classify_race(stopped, 0, seed);
    if (stopped[0].lane != 1 || stopped[0].times != std::array{81.f, 168.f, 252.f} ||
        stopped[1].eligible || stopped[1].times != std::array{10.f, 99999.f, 99999.f})
        throw std::logic_error("A forced end used partial human splits as sector targets");

    // The last namesake is unfinished. A real human crossing still latches
    // its partial clocks as the reference, rather than falling back to 80s.
    std::array<RaceResult, 3> namesakes{{
        {.times = {10, 20, 30}, .crossed = true, .name = "Craig"},
        {.times = {9, 18, 0}, .name = "Craig"},
        {.name = "craig"}
    }};
    seed = 1;
    classify_race(namesakes, 0, seed);
    if (namesakes[0].lane != 2 || namesakes[2].lane != 1 || namesakes[2].eligible ||
        namesakes[2].times != std::array{9.f, 18.f, 0.f} || namesakes[2].synthesized[2] ||
        namesakes[0].times != std::array{10.f, 26.f, 12.f} || !namesakes[0].eligible)
        throw std::logic_error("Reference selection lost the last exact name or the earlier crossing latch");

    // Craig (Keith's US display name) beats the local Craig to the finish.
    // The human posted the later first split; neither actor owns all three.
    std::array<RaceResult, 3> actors{{
        {.times = {12, 24, 0}, .name = "Craig"},
        {.times = {10, 25, 40}, .crossed = true, .name = "Craig"},
        {.name = "craig"}
    }};
    post_race_clocks(actors);
    if (actors[0].times != std::array{12.f, 25.f, 40.f} || !actors[0].crossed || !actors[0].eligible ||
        actors[1].times != std::array<float, 3>{} || actors[1].crossed || actors[1].eligible)
        throw std::logic_error("Namesakes did not post the latest clock at each gate to the first result row");
    seed = 1;
    classify_race(actors, 0, seed);
    if (actors[0].lane != 2 || actors[0].times != std::array{1.f, 8.f, 12.f} ||
        actors[1].lane != 0 || actors[2].lane != 1 || actors[2].eligible ||
        actors[2].times != std::array<float, 3>{} || actors[2].synthesized[2])
        throw std::logic_error("A namesake crossing lost the blank last reference or used the default sector times");
}

void installed(const fs::path& root) {
    const Installation game(root);
    const auto race = arcade_race(game, easy, "data/characters/akiko/plrcnf.txt", board, 17);
    expect(race.human, "Player", "Akiko", "Board_13", 0);
    const auto& cpu = race.opponents;
    if (cpu.size() != 5) throw std::logic_error("Incomplete Village Easy field");
    expect(cpu[0], game_edition(game) == "Boarder Zone" ? "Craig" : "Keith", "Keith", "Board_2", .5f);
    expect(cpu[1], "Vincent", "Vincent", "Board_3", 0);
    expect(cpu[2], "Karl", "Karl", "Board_4", 0);
    expect(cpu[3], "Ulrika", "Ulrika", "Board_5", 0);
    expect(cpu[4], "Mike", "Mike", "Board_8", 1);

    LiveRide human(game, race.course, career_character(race.human), career_board(race.human), "night");
    RaceField field(game, race, human);
    const auto report = field.report();
    const auto& rows = report.at("riders");
    if (rows.size() != 6 || rows[0].at("human") != true || rows[0].at("name") != "Player" ||
        rows[0].at("board") != "Board_13" || rows[0].at("board_config") != board || &field.rider(0) != &human)
        throw std::logic_error("Arcade human was not placed first");
    std::uint32_t seed = 17;
    constexpr std::array ratings{.5f, 0.f, 0.f, 0.f, 1.f};
    const auto routes = rival_routes(game, easy, ratings, seed);
    for (std::size_t i = 0; i < cpu.size(); ++i) {
        const auto& row = rows.at(i + 1);
        if (row.at("board_config") != "data/boards/board_1/boardcnf.txt")
            throw std::logic_error("CPU used the roster entry instead of board index zero");
        if (row.at("lane") != i + 1 || row.at("name") != cpu[i].name || row.at("character") != cpu[i].character ||
            row.at("rating") != ratings[i] || row.at("board") != cpu[i].board || row.at("route") != routes[i].number ||
            row.at("bucket") != routes[i].bucket)
            throw std::logic_error("Arcade routes or lane reports did not follow the selected field");
    }

    for (int heat = 0; heat < 2; ++heat) {
        if (heat) field.restart();
        for (int tick = 0; tick <= 301; ++tick) {
            if (tick) field.step({}, false);
            const auto& local = human.frame();
            if (local.released != (tick == 301))
                throw std::logic_error("Arcade player released outside the Village countdown boundary");
            for (std::size_t lane = 1; lane < field.size(); ++lane) {
                const auto& rival = field.rider(lane).frame();
                if (rival.released != local.released || rival.seconds_to_release != local.seconds_to_release ||
                    rival.ready != local.ready || rival.go != local.go)
                    throw std::logic_error("Arcade rivals inherited the Championship start stagger");
            }
        }
    }

    const auto medium = arcade_race(game, "data/levels/alpine/tracks/medium/resource_config.txt",
                                    "data/characters/vincent/plrcnf.txt", board, 1);
    expect(medium.opponents.at(2), "Karl", "Karl", "Board_4", .5f);
    expect(medium.opponents.at(3), "Ulrika", "Ulrika", "Board_5", .25f);
    const auto hard = arcade_race(game, "data/levels/forest/tracks/hard/resource_config.txt",
                                  "data/characters/ulrika/plrcnf.txt", board, 1);
    expect(hard.opponents.at(3), "Karl", "Karl", "Board_4", .75f);
    expect(hard.opponents.at(4), "Mike", "Mike", "Board_8", 1);
}

void championship_ratings(const fs::path& root) {
    Workspace overlay(fs::temp_directory_path() / "boarder-championship-ratings");
    const auto path = overlay.root / ratings_file;
    fs::create_directories(path.parent_path());
    std::ofstream(path) << "player_0=.25;player_2=.625;";
    const Installation game(root, {overlay.root});

    Championship race;
    race.seed = 17;
    race.career.completed[0] = 2; // Village Easy
    race.career.human = {"Akiko", "Akiko", "Board_13"};
    race.career.opponents = {{"Keith", "Keith", "Board_2"}, {"Vincent", "Vincent", "Board_3"}};
    race.qualifier = Qualifier::Time;
    race.grid.order = {0, 2, 1};
    const auto& player = race.career.human;
    LiveRide human(game, race.course(), career_character(player), career_board(player), "night");
    RaceField field(game, race, human);
    const auto report = field.report();
    const auto& rows = report.at("riders");
    if (rows.at(0).at("rating") != .25f || rows.at(1).at("human") != true || rows.at(2).at("rating") != 1.f)
        throw std::logic_error("Championship did not consume the defaulted ratings in CPU order");
}
} // namespace

int main(int argc, char** argv) try {
    synthetic();
    classification();
    for (int i = 1; i < argc; ++i) {
        installed(argv[i]);
        championship_ratings(argv[i]);
    }
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
