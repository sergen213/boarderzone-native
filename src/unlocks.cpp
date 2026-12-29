#include "unlocks.hpp"
#include "installation.hpp"
#include "legacy_text.hpp"
#include "roster_items.hpp"
#include "save_data.hpp"
#include "snapshot.hpp"
#include "world_config.hpp"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <fstream>
#include <map>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace boarder {
namespace {
using Boards = decltype(Unlocks::boards);
constexpr auto board_file = "Available_Boards.txt";
constexpr auto level_file = "Available_Levels.txt";
constexpr auto mask_file = "track-mask.txt";
constexpr std::string_view hall_prefix = "\"ID_HALL_OF_FAME_TRACK_SELECTION_TRACK_";
constexpr std::array level_names{"Easy", "Medium", "Hard"};
constexpr std::array<std::size_t, 3> board_counts{4, 7, 10};

void require_file(const fs::path& path) {
    if (!fs::is_regular_file(fs::symlink_status(path)) || fs::file_size(path) > save_byte_limit)
        throw std::runtime_error("Invalid unlock file: " + path.string());
}

template<class Integer>
Integer parse_mask(std::string_view value, const char* name) {
    Integer mask;
    const auto end = value.data() + value.size();
    const auto [next, error] = std::from_chars(value.data(), end, mask);
    if (error != std::errc{} || next != end) throw std::runtime_error("Invalid " + std::string(name) + " mask");
    return mask;
}

// Both Windows hosts register masks as signed 32-bit Defaults.txt fields.
auto parse_windows_mask(std::string_view value, const char* name) {
    if (value.size() > 1 && value.front() == '+' && value[1] >= '0' && value[1] <= '9') value.remove_prefix(1);
    return static_cast<std::uint32_t>(parse_mask<std::int32_t>(value, name));
}

const fs::path* saved_file(const Installation& game, const char* key, const fs::path& companion) {
    if (!companion.empty()) return &companion;
    const auto it = game.files().find(key);
    return it == game.files().end() ? nullptr : &it->second;
}

// B 44a080/44a117-44a1fc (E -0x10) registers the mask and radio button
// IDs before HTL 10001950 reads assignments. Omitted fields keep their values.
Settings read_defaults(const Installation& game, const fs::path& companion = {}) {
    const auto* path = saved_file(game, "saved_data/defaults.txt", companion);
    if (!path) return {};
    require_file(*path);
    auto settings = read_settings(*path);
    for (auto& item : settings) item.name = resource_key(item.name);
    return settings;
}

const Setting* default_field(const Settings& settings, std::string_view name) {
    const Setting* field = nullptr;
    for (const auto& item : settings) {
        if (item.name != name) continue;
        if (field) throw std::runtime_error("Duplicate " + item.name + " in Defaults.txt");
        field = &item;
    }
    return field;
}

// US 44a26a/44a2d0, EU 44a25a/44a2c0 register string items at +7c/+8c.
// Keep the original config bytes: these are single roster directory names,
// not paths, display names or a closed list of stock button IDs.
void validate_default_item(std::string_view id) {
    if (id.size() > save_byte_limit || id.find_first_not_of(' ') == id.npos || id == "." || id == ".." ||
        std::ranges::any_of(id, [](unsigned char c) {
            return c < 32 || c == 127 || c == '"' || c == '/' || c == '\\' || c == ':';
        }))
        throw std::runtime_error("Invalid roster item in Defaults.txt");
}

// B 402bb0 reads a numeric bool, unlike the quoted button IDs.
bool default_flag(const Settings& settings, std::string_view name) {
    const auto* field = default_field(settings, name);
    if (!field || field->value == "0") return false;
    if (field->value == "1") return true;
    throw std::runtime_error("Invalid " + field->name + " in Defaults.txt");
}

// B 43ff50, 43f400, 443eb0: exact button IDs, not numbers or directory names.
// The first button in each list is the registered default.
struct Button {
    std::string_view id;
    const char* directory;
};
constexpr Button environments[]{
    {"ID_ENVIRONMENT_SELECTION_ENVIRONMENT_1", "alpine"},
    {"ID_ENVIRONMENT_SELECTION_ENVIRONMENT_2", "forest"},
    {"ID_ENVIRONMENT_SELECTION_ENVIRONMENT_3", "village"},
};
constexpr Button tracks[]{
    {"ID_TRACK_SELECTION_TRACK_1", "easy"},
    {"ID_TRACK_SELECTION_TRACK_2", "medium"},
    {"ID_TRACK_SELECTION_TRACK_3", "hard"},
};
constexpr Button stances[]{
    {"ID_STANCE_SELECTION_REGULAR", "regular"},
    {"ID_STANCE_SELECTION_GOOFY", "goofy"},
};
constexpr Button daytimes[]{
    {"ID_DAYTIME_SELECTION_DAY", "day"},
    {"ID_DAYTIME_SELECTION_CLOUDY", "cloudy"},
    {"ID_DAYTIME_SELECTION_SUNSET", "sunset"},
    {"ID_DAYTIME_SELECTION_NIGHT", "night"},
};

const char* selection(const Settings& settings, std::string_view name, const auto& buttons) {
    const auto* field = default_field(settings, name);
    if (!field) return buttons[0].directory;
    const std::string_view value = field->value;
    if (value.size() >= 2 && value.front() == '"' && value.back() == '"') {
        const auto id = value.substr(1, value.size() - 2);
        for (const auto& button : buttons)
            if (button.id == id) return button.directory;
    }
    throw std::runtime_error("Invalid " + field->name + " in Defaults.txt");
}

auto board_index(const Boards& boards) {
    if (boards.empty() || boards.size() > save_record_limit) throw std::runtime_error("Invalid board count");
    std::map<std::string, std::size_t> names;
    for (std::size_t i = 0; i < boards.size(); ++i) {
        const auto& id = boards[i].first;
        auto key = resource_key(id);
        if (key.contains('/') || !names.emplace(std::move(key), i).second)
            throw std::runtime_error("Invalid or duplicate board item: " + id);
    }
    return names;
}

Boards load_boards(const fs::path& path) {
    require_file(path);
    auto data = inspect_save_data(path);
    auto& entries = data.at("entries");
    Boards boards;
    boards.reserve(entries.size());
    for (auto& entry : entries)
        boards.emplace_back(std::move(entry.at("id").get_ref<std::string&>()), entry.at("available").get<bool>());
    board_index(boards);
    return boards;
}

// B 44af6b: saved order replaces the whole list, not just the flags. Resolve
// a requested race board against the catalog, not the possibly shorter save.
Boards installed_boards(const Installation& game, std::string* selection, const fs::path& companion = {}) {
    const auto entries = read_settings(game.require("data/boards/board_types.txt"));
    const auto key = selection ? resource_key(*selection) : std::string{};
    Boards catalog;
    catalog.reserve(entries.size());
    auto selected = entries.size();
    for (const auto& entry : entries) {
        const auto config = resource_key(text(entry.children, "board_config_file"));
        game.require(config);
        if (config == key) selected = catalog.size();
        catalog.emplace_back(roster_item_id(config), false);
    }
    if (selection) {
        if (selected == catalog.size()) throw std::runtime_error("Not a selectable race item: " + key);
        *selection = catalog[selected].first;
    }
    const auto names = board_index(catalog);
    const auto* saved = saved_file(game, "saved_data/available_boards.txt", companion);
    if (!saved) {
        // B 44b0bb..44b54d builds the menu by ID, not board_types order.
        // Keep any additional community entries in their own relative order.
        constexpr std::array originals{"Board_1", "Board_2", "Board_3", "Board_4", "Board_5",
                                       "Board_8", "Board_10", "Board_11", "Board_12", "Board_13"};
        auto next = catalog.begin();
        for (auto id : originals) {
            const auto found = std::find_if(next, catalog.end(), [&](const auto& item) { return item.first == id; });
            if (found == catalog.end()) continue;
            if (found != next) std::rotate(next, found, found + 1);
            ++next;
        }
        for (std::size_t i = 0; i < catalog.size(); ++i) catalog[i].second = i < board_counts[0];
        return catalog;
    }
    auto boards = load_boards(*saved);
    for (auto& [id, available] : boards) {
        const auto match = names.find(resource_key(id));
        if (match == names.end()) throw std::runtime_error("Unknown saved board: " + id);
        id = std::move(catalog[match->second].first);
    }
    return boards;
}

// B 44ad13 reads three labels but assigns the flags by position.
std::array<bool, 3> load_levels(const fs::path& path) {
    require_file(path);
    const auto data = inspect_save_data(path);
    const auto& entries = data.at("entries");
    std::array<bool, 3> levels;
    if (entries.size() != levels.size()) throw std::runtime_error("Expected three saved level flags");
    for (std::size_t i = 0; i < levels.size(); ++i) levels[i] = entries.at(i).at("available").get<bool>();
    return levels;
}

// B 44cfa5/44d182: quoted item names, boolean digits and commas between rows.
std::string availability_text(std::size_t count, auto row) {
    std::string out = "{\r\n";
    for (std::size_t i = 0; i < count; ++i) {
        const auto& [name, enabled] = row(i);
        out += "\t\"";
        std::string_view text = name;
        while (!text.empty()) {
            const auto byte = take_latin1_byte(text);
            if (byte < 32 || byte == 127 || byte == '"') throw std::runtime_error("Invalid saved item name");
            if (out.size() >= save_byte_limit) throw std::runtime_error("Availability file too large");
            out += static_cast<char>(byte);
        }
        out += enabled ? "\",1" : "\",0";
        out += i + 1 == count ? "\r\n" : ",\r\n";
    }
    out += "}\r\n";
    if (out.size() > save_byte_limit) throw std::runtime_error("Availability file too large");
    return out;
}

} // namespace

std::string first_board_config(const Installation& game) {
    // G 10092033..10092121 appends entries in file order.
    const auto entries = read_settings(game.require("data/boards/board_types.txt"));
    return resource_key(text(block(entries, "board"), "board_config_file"));
}

std::vector<std::string> race_boards(const Installation& game, std::string& selected_board) {
    auto boards = installed_boards(game, &selected_board);
    std::vector<std::string> order;
    order.reserve(boards.size());
    // Opponents cycle through the entire list, including locked boards.
    for (auto& board : boards) order.push_back(std::move(board.first));
    return order;
}

CourseDefaults read_course_defaults(const Installation& game) {
    const auto settings = read_defaults(game);
    CourseDefaults defaults{selection(settings, "default_environment", environments),
                            selection(settings, "default_level", tracks),
                            selection(settings, "default_daytime", daytimes),
                            std::string_view(selection(settings, "default_stance", stances)) == "goofy"};
    auto item = [&](std::string_view name, std::string& id) {
        if (const auto* field = default_field(settings, name)) {
            id = text(*field);
            validate_default_item(id);
        }
    };
    item("default_character", defaults.character);
    item("default_board", defaults.board);
    // B 402bf0 reads a signed int; 448c56 unpacks just the five numbered slots.
    if (const auto* players = default_field(settings, "attack_players"))
        defaults.ghosts = parse_windows_mask(players->value, "attack_players") & 31u;
    defaults.lock_ghosts = default_flag(settings, "attack_plrs_locked");
    defaults.guide = default_flag(settings, "guide");
    if (const auto* hall = default_field(settings, "default_hall_of_fame_track")) {
        const std::string_view value = hall->value;
        if (!value.starts_with(hall_prefix) || value.size() != hall_prefix.size() + 2 || value.back() != '"' ||
            unsigned(value[hall_prefix.size()] - '0') >= 5)
            throw std::runtime_error("Invalid Hall of Fame selection in Defaults.txt");
        defaults.hall_track = value[hall_prefix.size()] - '0';
    }
    return defaults;
}

bool track_available(const Unlocks& unlocks, std::string_view difficulty) {
    // B 453b2c/453bad/453c0d: one bit per track, independent of level items.
    for (std::size_t i = 0; i < std::size(tracks); ++i)
        if (difficulty == tracks[i].directory) return (unlocks.track_mask & (1u << i)) != 0;
    return false;
}

namespace {
struct CompanionFiles {
    fs::path boards, levels, defaults;
};

Unlocks read_availability(const Installation& game, const CompanionFiles& files) {
    Unlocks unlocks;
    unlocks.boards = installed_boards(game, nullptr, files.boards);
    if (const auto* levels = saved_file(game, "saved_data/available_levels.txt", files.levels))
        unlocks.levels = load_levels(*levels);
    const auto settings = read_defaults(game, files.defaults);
    if (const auto* tracks_field = default_field(settings, "available_tracks"))
        unlocks.track_mask = parse_windows_mask(tracks_field->value, "available_tracks");
    return unlocks;
}

bool same_filename(std::string_view name, std::string_view lower) {
    return std::ranges::equal(name, lower, [](char c, char expected) {
        return (c >= 'A' && c <= 'Z' ? c + 'a' - 'A' : c) == expected;
    });
}
} // namespace

Unlocks read_unlocks(const Installation& game) {
    return read_availability(game, {});
}

CareerCompanions import_career_companions(const Installation& game, const fs::path& slot, int club) {
    const auto parent = fs::absolute(slot).parent_path();
    bool native_unlocks = false;
    CompanionFiles files;
    fs::path index;
    // Data/Boards also contains an Available_Boards.txt in a different
    // format. Never interpret arbitrary files beside a loose .sav.
    if (same_filename(parent.filename().native(), "saved_data")) {
        require_directory(parent);
        native_unlocks = fs::exists(fs::symlink_status(parent / mask_file));
        for (const auto& entry : fs::directory_iterator(parent)) {
            const auto name = entry.path().filename();
            fs::path* file;
            // The index identifies the player regardless of the unlock format.
            if (same_filename(name.native(), "saved_players.txt")) file = &index;
            else if (native_unlocks) continue;
            else if (same_filename(name.native(), "available_boards.txt")) file = &files.boards;
            else if (same_filename(name.native(), "available_levels.txt")) file = &files.levels;
            else if (same_filename(name.native(), "defaults.txt")) file = &files.defaults;
            else continue;
            if (!file->empty()) throw std::runtime_error("Ambiguous save companions: " + file->string() +
                                                        " and " + entry.path().string());
            *file = entry.path();
        }
    }
    CareerCompanions result{native_unlocks ? load_unlocks(parent) : read_availability(game, files), {}};
    if (!index.empty()) {
        require_file(index);
        result.indexed_name = indexed_player_name(index, slot);
    }
    // B 41c280 selects the current level, not every past promotion.
    if (!native_unlocks) result.unlocks.levels.at(club - 1) = true;
    return result;
}

void promote_unlocks(Unlocks& unlocks, int new_club) {
    if (new_club < 1 || new_club > 3) throw std::runtime_error("Invalid promotion club");
    // B 41fd3c/420209 enables a prefix of tracks and boards. B 41c280
    // separately selects just the new club's level, not every lower level.
    unlocks.track_mask |= (1u << new_club) - 1;
    unlocks.levels[new_club - 1] = true;
    const auto count = std::min(board_counts[new_club - 1], unlocks.boards.size());
    for (std::size_t i = 0; i < count; ++i) unlocks.boards[i].second = true;
}

namespace {
void write_availability(const fs::path& saved_data, const Unlocks& unlocks) {
    board_index(unlocks.boards);
    write_new(saved_data / board_file, availability_text(unlocks.boards.size(),
        [&](std::size_t i) -> const auto& { return unlocks.boards[i]; }));
    write_new(saved_data / level_file, availability_text(unlocks.levels.size(),
        [&](std::size_t i) { return std::pair{level_names[i], unlocks.levels[i]}; }));
}

// B 449fcc..44a585 registers initial values before reading assignments.
// Leave unrelated device and graphics choices to the frontend.
std::string windows_defaults(unsigned track_mask, const CourseDefaults& defaults) {
    if (defaults.ghosts > 31 || defaults.hall_track >= 5)
        throw std::runtime_error("Invalid Windows menu flags or track selection");
    std::string out;
    auto number = [&](std::string_view name, auto value) {
        out += name;
        out += "\t= ";
        out += std::to_string(value);
        out += ";\r\n";
    };
    auto quoted = [&](std::string_view name, std::string_view id) {
        out += name;
        out += "\t= \"";
        out += id;
        out += "\";\r\n";
    };
    auto button = [&](std::string_view name, const auto& buttons, std::string_view choice) {
        for (const auto& item : buttons)
            if (item.directory == choice) return quoted(name, item.id);
        throw std::runtime_error("Invalid Windows menu choice: " + std::string(name));
    };
    validate_default_item(defaults.character);
    validate_default_item(defaults.board);
    number("guide", defaults.guide);
    number("attack_players", defaults.ghosts);
    number("attack_plrs_locked", defaults.lock_ghosts);
    number("available_tracks", static_cast<std::int32_t>(track_mask));
    button("default_environment", environments, defaults.environment);
    button("default_level", tracks, defaults.difficulty);
    button("default_daytime", daytimes, defaults.weather);
    button("default_stance", stances, defaults.goofy ? "goofy" : "regular");
    quoted("default_character", defaults.character);
    quoted("default_board", defaults.board);
    out += "default_hall_of_fame_track\t= ";
    out += hall_prefix;
    out += std::to_string(defaults.hall_track);
    out += "\";\r\n";
    if (out.size() > save_byte_limit) throw std::runtime_error("Defaults.txt too large");
    return out;
}
} // namespace

void write_unlocks(const fs::path& saved_data, const Unlocks& unlocks) {
    require_directory(saved_data);
    write_availability(saved_data, unlocks);
    write_new(saved_data / mask_file, std::to_string(unlocks.track_mask) + '\n');
}

void write_windows_unlocks(const fs::path& saved_data, const Unlocks& unlocks, const CourseDefaults& defaults) {
    require_directory(saved_data);
    if (fs::directory_iterator(saved_data) != fs::directory_iterator{})
        throw std::runtime_error("Expected empty Saved_Data directory: " + saved_data.string());
    const auto settings = windows_defaults(unlocks.track_mask, defaults);
    write_availability(saved_data, unlocks);
    write_new(saved_data / "Defaults.txt", settings);
}

Unlocks load_unlocks(const fs::path& saved_data) {
    require_directory(saved_data);
    Unlocks unlocks;
    unlocks.boards = load_boards(saved_data / board_file);
    unlocks.levels = load_levels(saved_data / level_file);
    const auto path = saved_data / mask_file;
    require_file(path);
    std::ifstream input(path, std::ios::binary);
    std::string mask;
    if (!std::getline(input, mask) || input.peek() != std::char_traits<char>::eof() || input.bad())
        throw std::runtime_error("Cannot read track mask: " + path.string());
    unlocks.track_mask = parse_mask<unsigned>(mask, "available_tracks");
    return unlocks;
}
} // namespace boarder
