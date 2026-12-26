#include "career.hpp"
#include "installation.hpp"
#include "roster_items.hpp"
#include "save_data.hpp"
#include "world_config.hpp"

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>

namespace {
using namespace boarder;

struct Fixture {
    fs::path root;
    Fixture() {
        auto pattern = (fs::temp_directory_path() / "boarder-roster-XXXXXX").string();
        if (!mkdtemp(pattern.data())) throw std::runtime_error("Cannot create career fixture");
        root = pattern;
    }
    ~Fixture() { std::error_code error; fs::remove_all(root, error); }
    std::ofstream file(const fs::path& key) const {
        fs::create_directories((root / key).parent_path());
        std::ofstream output(root / key);
        output.exceptions(std::ios::failbit | std::ios::badbit);
        return output;
    }
};
void reject(auto action) {
    try { action(); } catch (const std::runtime_error&) { return; }
    throw std::logic_error("Accepted invalid career roster");
}

void synthetic() {
    const Fixture fixture;
    constexpr auto names = "data/general/ai_plr_config.txt";
    constexpr auto actor = "data/characters/karl/plrcnf.txt";
    constexpr auto board = "data/boards/deck2/boardcnf.txt";
    fixture.file(names) << "AI_Player {name=\"Zo\xeb\";sex=0;rating=0;};\n"
                           "AI_Player {name=\"Other\";sex=1;rating=1;};\n";
    {
        auto roster = fixture.file("data/characters/player_types.txt");
        const auto add = [&](const std::string& id) {
            const auto path = "data/characters/" + id + "/plrcnf.txt";
            fixture.file(path) << "player_name=\"Internal\";";
            roster << "player {player_config_file=\"" << path << "\";};\n";
        };
        // A reordered catalog must not make a spectator playable or reshuffle
        // the opponents. Put every playable character past the first six.
        add("ghost_1");
        add("guide");
        for (int i = 30; i > 0; --i) add("bulk_" + std::to_string(i));
        for (const auto id : {"keith", "akiko", "mike", "vincent", "ulrika", "karl"}) add(id);
    }
    fixture.file("data/boards/board_types.txt") << "board {board_config_file=\"data/boards/deck1/boardcnf.txt\";};\n"
                                                << "board {board_config_file=\"" << board << "\";};\n";
    fixture.file("data/boards/deck1/boardcnf.txt");
    fixture.file(board);
    fixture.file("saved_data/available_boards.txt") << R"({"Deck2",1,"Deck1",0})";
    fixture.file("saved_data/saved_players.txt") << "005 {\"0\",\"Player\",\"17\",\"Ren\xe9\"}";
    const Installation game(fixture.root);
    std::uint32_t seed = 1;
    reject([&] { create_career(game, "René", actor, board, seed); });
    reject([&] { create_career(game, "Zoë", actor, board, seed); });
    reject([&] { create_career(game, "player", "data/characters/bulk_30/plrcnf.txt", board, seed); });
    reject([&] { create_career(game, "player", "data/characters/ghost_1/plrcnf.txt", board, seed); });
    const auto career = create_career(game, "player", actor, board, seed);
    const auto& cpu = career.opponents;
    if (career.human.character != "Karl" || career.human.board != "Deck2" ||
        cpu.at(0).name != "Other" || cpu[0].character != "Bulk_29" || cpu[0].board != "Deck2" ||
        cpu.at(1).name != "Zoë" || cpu[1].character != "Bulk_23" || cpu[1].board != "Deck1" ||
        cpu.at(8).character != "Karl" || cpu.at(12).character != "Bulk_29" || cpu.at(13).character != "Bulk_23" ||
        cpu.at(34).name != "Other" || seed != 0x3e1203c8u)
        throw std::logic_error("Incorrect name wrap, actor reuse, saved board order or stream position");
    fixture.file(names) << "AI_Player {rating=0;};";
    seed = 0xffffffffu;
    reject([&] { create_career(game, "Dummy", actor, board, seed); });
    const auto single = create_career(game, "dummy", actor, board, seed);
    if (single.opponents.at(0).name != "Dummy" || single.opponents[0].character != "Bulk_8" ||
        single.opponents[0].rating != 0.444797903f || single.opponents.at(34).rating != 0.151321739f ||
        seed != 0x8a3e5267u)
        throw std::logic_error("Wrong one-entry draw sequence, default name, sex or generated rating");
    fixture.file(names) << "Other {name=\"Ignore\";}; AI_Player {name=\"Zo\xeb\";};"
                           "AI_Player {sex=0;}; AI_Player {name=\"Zo\xeb\";sex=0;};";
    const auto reserved = opponent_names(game);
    if (reserved != std::vector<std::string>{"Zoë", "Dummy", "Zoë"})
        throw std::logic_error("Lost a duplicate, default or Latin-1 opponent name");
    for (const auto& name : reserved)
        reject([&] { create_career(game, name, actor, board, seed); });
    reject([&] { create_career(game, "", actor, board, seed); });
    const auto mixed = create_career(game, "zoë", actor, board, seed);
    int duplicates = 0;
    for (const auto& opponent : mixed.opponents)
        if (opponent.name == "Zoë") ++duplicates;
    // Eleven whole passes through the pool, then two more draws.
    if (duplicates != 23 && duplicates != 24)
        throw std::logic_error("Duplicate names lost their weighting in the career pool");
    const auto before = seed;
    for (const auto config : {"AI_Player {name=\"Valid\";}; AI_Player {name=\"Only\";sex=2;};",
                              "Other {name=\"Not an opponent\";};", ""}) {
        fixture.file(names) << config;
        reject([&] { opponent_names(game); });
        reject([&] { create_career(game, "player", actor, board, seed); });
    }
    if (seed != before) throw std::logic_error("Invalid roster consumed random draws");
}

void installed(const Installation& game) {
    const auto catalog = inspect_installation(game);
    const auto entries = read_settings(game.require("data/general/ai_plr_config.txt"));
    const auto reserved = opponent_names(game);
    if (reserved.size() != entries.size()) throw std::logic_error("Incomplete installed opponent list");
    std::uint32_t seed = 1;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        if (reserved[i] != decode_player_text(text(entries[i].children, "name")))
            throw std::logic_error("Wrong installed opponent name at row " + std::to_string(i));
    }
    // Seed 1 never selects row 3, but the host still reserves its name.
    reject([&] { create_career(game, reserved.at(3), catalog.characters.at(1), catalog.boards.at(2), seed); });
    const auto career = create_career(game, "Test racer", catalog.characters.at(1), catalog.boards.at(2), seed);
    // Independently derived slot numbers for the two supplied editions, seed 1.
    constexpr unsigned names[]{41, 21, 36, 17, 13, 12, 8, 24, 42, 43, 37, 40, 29, 38, 15, 6, 9, 25,
                               35, 30, 18, 16, 19, 5, 2, 4, 0, 1, 34, 28, 31, 23, 27, 32, 33};
    constexpr unsigned actors[]{20, 33, 18, 14, 11, 27, 24, 20, 33, 18, 14, 27, 24, 20, 33, 18, 14, 27,
                                24, 20, 33, 32, 29, 18, 14, 10, 27, 3, 24, 20, 33, 18, 14, 27, 24};
    const auto& cpu = career.opponents;
    if (cpu.size() != std::size(names) || seed != 0x187ebcaau ||
        cpu[0].rating != 0.499999672f || cpu[11].rating != 0.165681913f ||
        cpu[23].rating != 0.155004472f || cpu[34].rating != 0.155539244f)
        throw std::logic_error("Incorrect initial club roster or generated ratings");
    for (std::size_t i = 0; i < cpu.size(); ++i) {
        if (cpu[i].name != reserved.at(names[i]) ||
            resource_key("data/characters/" + cpu[i].character + "/plrcnf.txt") != catalog.characters.at(actors[i]) ||
            resource_key("data/boards/" + cpu[i].board + "/boardcnf.txt") != catalog.boards.at(i % catalog.boards.size()))
            throw std::logic_error("Incorrect opponent assignment at slot " + std::to_string(i));
        for (const auto& standing : cpu[i].standings)
            if (standing.points != 0 || standing.club != (i < 11 ? 1 : i < 23 ? 2 : 3))
                throw std::logic_error("Wrong initial club membership");
    }
}
} // namespace

int main(int argc, char** argv) {
    try {
        synthetic();
        for (int i = 1; i < argc; ++i) installed(Installation(argv[i]));
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
