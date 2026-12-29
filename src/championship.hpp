#pragma once
#include "camera_history.hpp"
#include "qualification.hpp"
#include "unlocks.hpp"
#include "installation.hpp"
#include <optional>
#include <nlohmann/json_fwd.hpp>

namespace boarder {
struct Championship {
    Career career;
    StandingOrder standings;
    std::uint32_t seed = 1;
    // --career-seed pins the cold clock independently of the mutable draw stream.
    std::optional<std::uint32_t> fixed_clock;
    unsigned revision = 0;
    int highest_club = 1;
    std::optional<Unlocks> unlocks;
    std::optional<Qualifier> qualifier;
    Qualification grid;
    // The downhill course is not already loaded by a Time qualifier.
    bool cold_race = false;
    // Launch state retained for a downhill race staged by a Time ride.
    std::optional<std::uint32_t> qualifying_placement;
    CameraVelocityHistory qualifying_observer{};
    // B/E 424114: the downhill game starts in Day and keeps its lighting between rides.
    std::string lighting = "day";

    enum class LightingDraw { Downhill, Qualification, Exhibition };
    std::string_view draw_lighting(LightingDraw event);
    std::uint32_t load_clock() const;

    void reopen_downhill_standings();
    void enter_series(Discipline discipline);
    void enable_current_level();
    std::string course() const;
    const CareerPlayer& player(std::size_t id) const;
    void recover_unlocks(const Installation& game);
    void equip(const Installation& game, std::string_view board);
    void skip_qualification(const Installation& game);
    void qualify_for_race(const Installation& game, Qualifier type, QualifyingResult human);
    RoundResult finish_race(std::span<const std::size_t> order);
    nlohmann::json summary() const;
};
std::string career_character(const CareerPlayer& player);
std::string career_board(const CareerPlayer& player);
nlohmann::json round_summary(const RoundResult& round);
std::string_view qualifier_name(Qualifier type);
Qualifier parse_qualifier(std::string_view name);
Championship load_championship(const fs::path& directory);
void require_career_items(const Installation& game, const Career& career);
// Publishes exactly one new generation. A stale open profile cannot replace
// another process's results. Revision zero requires a new destination.
void save_championship(const fs::path& directory, Championship& championship);
// Menu folders must be outside the installation, with no linked components.
fs::path championship_profile_path(const fs::path& game_root, const fs::path& directory);
// Fork the displayed round, not its history or any other files in the folder.
void copy_championship(const fs::path& game_root, const fs::path& source, unsigned revision,
                       const fs::path& destination, std::string name);
// Publish a separate Windows 005 tree. Never merge with a live Saved_Data.
void export_championship(const Installation& game, const fs::path& game_root, const fs::path& source,
                         const fs::path& destination, ClubPromotions promotions, std::optional<unsigned> revision = {});
} // namespace boarder
