#include "career.hpp"
#include "installation.hpp"
#include "roster_items.hpp"
#include "save_data.hpp"
#include "world_config.hpp"

#include <algorithm>
#include <cmath>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace boarder {
// The menu and the save use item names, not config paths or the model's
// player_name (which can have a prefix or different capitalization).
std::string roster_item_id(const std::string& config) {
    auto id = fs::path(config).parent_path().filename().string();
    if (id.empty()) throw std::runtime_error("Missing menu item directory: " + config);
    if (id.front() >= 'a' && id.front() <= 'z') id.front() -= 'a' - 'A';
    return id;
}

namespace {
fs::path find_save_entry(const fs::path& directory, std::string_view key) {
    fs::path match;
    for (const auto& entry : fs::directory_iterator(directory)) {
        const auto name = entry.path().filename();
        if (!std::ranges::equal(name.native(), key, [](char a, char b) {
            return (a >= 'A' && a <= 'Z' ? a + ('a' - 'A') : a) == b;
        })) continue;
        if (!match.empty()) throw std::runtime_error("Ambiguous Windows save path: " + entry.path().string());
        match = entry.path();
    }
    return match;
}

// US 44496c..4449de checks Saved_Players first, then every AI name, with
// std::string equality. The index itself supplies the names, not the .sav files.
void check_player_name(const Installation& game, const std::string& name) {
    if (name.empty()) throw std::runtime_error("Missing player name");
    try {
        const auto index = read_windows_player_index(game);
        if (std::ranges::contains(index.players, name, &WindowsPlayerSlot::name))
            throw std::runtime_error("Player name is already saved");
    } catch (const UnsupportedSaveIndexVersion&) {
        // US 44c9f5 / EU 44c9e5 register no names from an older index.
    }
}

std::vector<std::string> characters(const Installation& game, std::string& selection) {
    const auto entries = read_settings(game.require("data/characters/player_types.txt"));
    std::vector<std::string> names;
    names.reserve(entries.size());
    const auto key = resource_key(selection);
    std::size_t selected = entries.size();
    for (const auto& entry : entries) {
        const auto config = resource_key(text(entry.children, "player_config_file"));
        game.require(config);
        if (key == config) selected = names.size();
        names.push_back(roster_item_id(config));
    }
    if (selected == names.size() || !std::ranges::contains(playable_riders, names[selected]))
        throw std::runtime_error("Not a selectable race item: " + key);
    selection = names[selected];
    return names;
}

struct Candidate {
    std::string name;
    bool male;
};

template<typename Row>
std::vector<Row> read_opponents(const Installation& game, auto make_row) {
    const auto entries = read_settings(game.require("data/general/ai_plr_config.txt"));
    std::vector<Row> result;
    result.reserve(entries.size());
    for (const auto& entry : entries) {
        if (entry.name != "AI_Player") continue;
        // US 44926b..44939c / EU 44925b..44938c bind these defaults before
        // reading the block. HTL 100016c0/10001950 matches exact identifiers
        // and applies each assignment in file order. Drafts reroll the rating.
        std::string name = "Dummy";
        bool male = true;
        for (const auto& field : entry.children) {
            if (field.name == "name") {
                name = decode_player_text(text(field));
            } else if (field.name == "sex") {
                const float sex = number(field);
                if (sex != 0 && sex != 1) throw std::runtime_error("Invalid opponent sex: " + name);
                male = sex != 0;
            }
        }
        result.push_back(make_row(std::move(name), male));
    }
    if (result.empty()) throw std::runtime_error("No career opponents configured");
    return result;
}

std::vector<Candidate> opponent_pool(const Installation& game) {
    return read_opponents<Candidate>(game, [](std::string name, bool male) {
        return Candidate{std::move(name), male};
    });
}

// Forward swaps, including a draw for the last (one-element) suffix.
void shuffle_roster(auto& entries, std::uint32_t& seed) {
    for (std::size_t i = 0; i < entries.size(); ++i)
        std::swap(entries[i], entries[i + career_random(seed) % (entries.size() - i)]);
}

Career build_career(const Installation& game, std::string name, std::string character, std::string board,
                    std::vector<Candidate> pool, std::uint32_t& seed, CareerRosterCursor* cursor,
                    bool indexed_player) {
    const auto actors = characters(game, character);
    const auto decks = race_boards(game, board);
    if (!indexed_player && !std::ranges::contains(decks, board))
        throw std::runtime_error("Board missing from saved career board list: " + board);
    // B 44f304..44f976 builds literal ID lists, independent of player_types
    // order. Unlike Arcade, the human's own model stays in the shuffle.
    std::array<std::string_view, 24> men{
        "Karl", "Bulk_6", "Bulk_7", "Bulk_8", "Bulk_9", "Bulk_10",
        "Keith", "Bulk_11", "Bulk_12", "Bulk_13", "Bulk_14", "Bulk_15",
        "Mike", "Bulk_16", "Bulk_17", "Bulk_18", "Bulk_19", "Bulk_20",
        "Vincent", "Bulk_26", "Bulk_27", "Bulk_28", "Bulk_29", "Bulk_30"};
    std::array<std::string_view, 12> women{
        "Akiko", "Bulk_1", "Bulk_2", "Bulk_3", "Bulk_4", "Bulk_5",
        "Ulrika", "Bulk_21", "Bulk_22", "Bulk_23", "Bulk_24", "Bulk_25"};
    const auto installed = [&](std::string_view id) { return std::ranges::contains(actors, id); };
    if (!std::ranges::all_of(men, installed) || !std::ranges::all_of(women, installed))
        throw std::runtime_error("Incomplete career character roster");
    shuffle_roster(pool, seed);
    shuffle_roster(men, seed);
    shuffle_roster(women, seed);

    Career career;
    career.human = {std::move(name), std::move(character), std::move(board)};
    career.opponents.reserve(35);
    // US 44fbd6/44fdb1, EU 44fbc6/44fda1 retain the next board between rebuilds.
    auto next_board = cursor ? cursor->next_board % decks.size() : 0;
    std::size_t male = 0, female = 0;
    for (int club = 1; club <= 3; ++club) {
        const int count = club == 1 ? 11 : 12;
        for (int slot = 0; slot < count; ++slot) {
            const auto i = career.opponents.size();
            const auto& candidate = pool[i % pool.size()];
            // 0x44fc64 uses the playable count, not the shuffled pool size.
            auto& player = career.opponents.emplace_back();
            player.name = candidate.name;
            player.character = candidate.male ? men[male++ % playable_riders.size()]
                                              : women[female++ % playable_riders.size()];
            player.board = decks[next_board];
            if (++next_board == decks.size()) next_board = 0;
            for (auto& standing : player.standings) standing.club = club;
            // 0x44fb6b..0x44fc13 generates a new rating, ignoring the table's
            // rating. Integer (club - 2) / 6 is zero in all three clubs.
            const double phase = (career_random(seed) % 10000) * double(0.1f);
            player.rating = static_cast<float>(0.5 * (0.65f + std::sin(phase) * 0.35f));
        }
    }
    if (cursor) cursor->next_board = next_board;
    return career;
}
} // namespace

WindowsPlayerIndex read_windows_player_index(const Installation& game) {
    // The chooser and new-player check reread the Windows index, not the
    // asset snapshot. Save files cannot be supplied by an asset overlay.
    const auto& root = game.base_root();
    if (!fs::is_directory(fs::symlink_status(root)))
        throw std::runtime_error("Invalid game directory: " + root.string());
    WindowsPlayerIndex index{find_save_entry(root, "saved_data"), {}};
    if (index.directory.empty()) return index;
    if (!fs::is_directory(fs::symlink_status(index.directory)))
        throw std::runtime_error("Invalid Windows save directory: " + index.directory.string());
    const auto file = find_save_entry(index.directory, "saved_players.txt");
    if (file.empty()) return index;
    if (!fs::is_regular_file(fs::symlink_status(file)))
        throw std::runtime_error("Invalid player index: " + file.string());
    auto data = inspect_save_data(file);
    auto& rows = data.at("players");
    index.players.reserve(rows.size());
    for (auto& row : rows)
        index.players.push_back({row.at("slot").get<int>(), std::move(row.at("name").get_ref<std::string&>())});
    return index;
}

std::vector<std::string> opponent_names(const Installation& game) {
    return read_opponents<std::string>(game, [](std::string name, bool) { return name; });
}

Career create_career(const Installation& game, std::string name, std::string character,
                     std::string board, std::uint32_t& seed, CareerRosterCursor* cursor) {
    check_player_name(game, name);
    auto pool = opponent_pool(game);
    if (std::ranges::contains(pool, name, &Candidate::name))
        throw std::runtime_error("Player name is already used by an opponent");
    return build_career(game, std::move(name), std::move(character), std::move(board), std::move(pool), seed, cursor, false);
}

Career start_indexed_career(const Installation& game, std::string name, std::uint32_t& seed,
                            CareerRosterCursor* cursor) {
    // US 44cb30/44cb4a, EU 44cb20/44cb3a give index entries fixed equipment,
    // separately from the board list and name reservations for new drafts.
    return build_career(game, std::move(name), "data/characters/akiko/plrcnf.txt",
                        "data/boards/board_1/boardcnf.txt", opponent_pool(game), seed, cursor, true);
}
} // namespace boarder
