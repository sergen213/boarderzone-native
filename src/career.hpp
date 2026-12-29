#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace boarder {
class Installation;

// In the order used by CareerPlayer::standings.
enum class Discipline { Downhill, BigAir, Halfpipe };

struct ClubStanding {
    int points = 0, club = 1;
    bool operator==(const ClubStanding&) const = default;
};
struct CareerPlayer {
    std::string name, character, board;
    std::array<ClubStanding, 3> standings{}; // championship, ramp, halfpipe
    float rating = 0; // only CPU ratings are saved
    bool operator==(const CareerPlayer&) const = default;
};
struct Career {
    CareerPlayer human;
    std::vector<CareerPlayer> opponents;
    // Championship races, original extra counter at +50, ramp events, pipe events.
    std::array<std::uint32_t, 4> completed{};
    bool operator==(const Career&) const = default;
};

// The front end draws from a single 15-bit stream, including skipped events.
inline unsigned career_random(std::uint32_t& seed) {
    seed = seed * 214013u + 2531011u;
    return (seed >> 16) & 32767u;
}

struct WindowsPlayerSlot { int slot; std::string name; };
struct WindowsPlayerIndex {
    std::filesystem::path directory;
    std::vector<WindowsPlayerSlot> players;
};
WindowsPlayerIndex read_windows_player_index(const Installation& game);

// Shared by opponent-field builds in a menu session, not by saved careers.
struct CareerRosterCursor { std::size_t next_board = 0; };

Career create_career(const Installation& game, std::string name, std::string character,
                     std::string board, std::uint32_t& seed, CareerRosterCursor* cursor = nullptr);
// Initialize a player already registered in the Windows index, without a saved roster.
Career start_indexed_career(const Installation& game, std::string name, std::uint32_t& seed,
                            CareerRosterCursor* cursor = nullptr);
Career read_career(const std::filesystem::path& file);
Career read_legacy_native_career(const std::filesystem::path& file);
enum class CareerFormat { NativeSnapshot, Windows005 };
std::string encode_career(const Career& career, CareerFormat format = CareerFormat::NativeSnapshot);
std::string encode_player_index(const std::vector<std::pair<int, std::string>>& slots);

// Opponent indices; the human occupies the index just past the last opponent.
std::vector<std::size_t> race_grid(const Career& career, Discipline discipline = Discipline::Downhill);
// Runtime club tables, separate from the roster in a 005 save. Each nonempty
// table contains all rider IDs in club order, retaining the previous order on ties.
struct StandingOrder {
    std::array<std::vector<std::size_t>, 3> disciplines;
    // Only clubs with repeated names can diverge from their saved rider totals.
    // Such a series keeps its table points by roster ID until the table closes.
    std::array<std::vector<int>, 3> live_points;
    int points(const Career& career, std::size_t column, std::size_t id) const;
    void clear(std::size_t column) {
        disciplines[column].clear();
        live_points[column].clear();
    }
    bool operator==(const StandingOrder&) const = default;
};
std::vector<std::size_t> club_ranking(const Career& career, Discipline discipline, const StandingOrder& standings);
// Club named by the ceremony for a one-based standing, not the saved transfer.
int ceremony_club(int previous_club, int standing);
struct RoundResult {
    int place = 0, points = 0, standing = 0, previous_club = 0;
    bool ceremony = false;
    struct ClubEntry { std::string name; int points; };
    std::vector<ClubEntry> ranking;
};
RoundResult award_race(Career& career, std::span<const std::size_t> finish_order, std::uint32_t& seed,
                       StandingOrder& standings, Discipline discipline = Discipline::Downhill);
} // namespace boarder
