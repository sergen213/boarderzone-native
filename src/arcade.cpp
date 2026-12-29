#include "arcade.hpp"
#include "championship.hpp"
#include "roster_items.hpp"
#include "save_data.hpp"
#include "world_config.hpp"
#include <algorithm>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace boarder {
std::string_view character_display_name(const Installation& game, std::string_view character) {
    // B 458eb9 (selector) and 418ddb (CPU) substitute the display name.
    // E 458d97 and 418dda keep the character ID. Never rename the assets.
    if (character == "Keith" && game_edition(game) == "Boarder Zone") return "Craig";
    return character;
}

std::string arcade_name(const Installation& game, std::string_view character) {
    // US 44a831 / EU 44a821 seed the load with nonlocalized "Player".
    // Only a successfully loaded empty setting falls back to the rider ID
    // in Arcade Race, Time Attack, Halfpipe and Ramp.
    const auto saved = game.files().find("saved_data/arcade_player.txt");
    if (saved != game.files().end()) {
        try {
            auto name = inspect_save_data(saved->second).at("name").get<std::string>();
            return name.empty() ? std::string(character) : std::move(name);
        } catch (const std::runtime_error&) {
            // An unreadable save does not replace the initial setting.
        }
    }
    return "Player";
}

std::string solo_rider_name(const Installation& game, CourseMode mode, std::string character) {
    if (mode != CourseMode::Practice) return arcade_name(game, character);
    // In Practice (43a920), US passes the display name through 455e10;
    // EU copies the character ID directly. Neither reads the Arcade save.
    if (const auto name = character_display_name(game, character); name != character)
        character = name;
    return character;
}

std::array<float, 5> course_rival_ratings(const Installation& game, std::string_view course) {
    const auto path = course_content_directory(course) + "ai_ratings.txt";
    std::array<float, 5> ratings;
    const auto file = game.files().find(path);
    if (file == game.files().end() || !std::ifstream(file->second, std::ios::binary)) {
        // B/E 418cf4..418d0f: a failed open leaves all five bound defaults.
        std::cerr << "Cannot open rival ratings: " << path << "; using defaults\n";
        ratings.fill(1.f);
        return ratings;
    }
    const auto config = read_settings(file->second);
    for (std::size_t i = 0; i < ratings.size(); ++i)
        ratings[i] = number(config, "player_" + std::to_string(i), 1.f);
    return ratings;
}

ArcadeRace arcade_race(const Installation& game, std::string_view course, std::string_view character_config,
                       std::string_view board_config, std::uint32_t seed, std::string_view session_name) {
    ArcadeRace race;
    race.seed = seed;
    race.course = resource_key(course);
    if (course_mode(race.course) != CourseMode::Downhill)
        throw std::runtime_error("Arcade racing requires a downhill track");
    game.require(race.course);

    const auto& menu = playable_riders;
    const auto character = resource_key(character_config);
    race.human.character = roster_item_id(character);
    if (!std::ranges::contains(menu, race.human.character) || character != career_character(race.human))
        throw std::runtime_error("Not an Arcade character: " + character);
    game.require(character);
    race.human.board = board_config;
    auto boards = race_boards(game, race.human.board);
    race.human.name = session_name.empty() ? arcade_name(game, race.human.character) : std::string(session_name);

    const auto ratings = course_rival_ratings(game, race.course);

    // B/E 418d52: both cursors advance even for the human's slot;
    // the sixth character wraps to player_0, never player_5.
    const auto count = std::min(menu.size(), boards.size());
    race.opponents.reserve(std::min(count, menu.size() - 1));
    for (std::size_t slot = 0; slot < count; ++slot) {
        if (menu[slot] == race.human.character) continue;
        auto& rival = race.opponents.emplace_back();
        rival.character = menu[slot];
        rival.name = character_display_name(game, rival.character);
        rival.board = std::move(boards[slot]);
        rival.rating = ratings[slot % ratings.size()];
        game.require(career_character(rival));
    }
    return race;
}
} // namespace boarder
