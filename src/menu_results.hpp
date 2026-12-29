#pragma once
#include "menu_art.hpp"
#include <nlohmann/json_fwd.hpp>

namespace boarder {
struct Championship;
enum class Discipline;

struct EventStandings {
    EventStandings(const MenuStrings& strings, Discipline discipline, const nlohmann::json& results);
    std::vector<std::vector<std::string>> rows;
    std::size_t human_row = 0;
};

// One installed Menu_Results_Shower: proportional columns share a common
// width across the whole table, including rows outside the viewport.
class MenuResults {
public:
    MenuResults(const Installation& game, const MenuStrings& strings, MenuFont& font,
                const MenuSelectionControl& control, const fs::path& records, std::string_view course);
    MenuResults(MenuFont& font, const MenuSelectionControl& control, const nlohmann::json& completed_round);
    MenuResults(const MenuStrings& strings, MenuFont& font, const MenuSelectionControl& control,
                const Championship& profile, Discipline discipline);
    MenuResults(MenuFont& font, const MenuSelectionControl& control,
                std::vector<std::vector<std::string>> rows, std::size_t human_row);
    void draw(QPainter& painter, const MenuFont& font, const MenuSprites& sprites,
              const MenuSelectionControl& control, double seconds, bool reduce_motion) const;
    bool scrolling() const { return rows_.size() > visible_; }
    bool scroll(int direction);
private:
    explicit MenuResults(const MenuStrings& strings);
    enum class ClubColumns { numbered, name_and_points };
    void add_club_rider(const std::string& name, int points, std::string_view player,
                       std::size_t rider_count, ClubColumns columns);
    void measure(MenuFont& font, const MenuSelectionControl& control);
    using Row = std::vector<std::string>;
    std::vector<Row> rows_;
    std::vector<MenuFont::Tone> club_tones_; // Includes the untinted heading when present.
    std::vector<float> widths_;
    float height_, spacing_;
    std::size_t visible_ = 0, offset_ = 0;
    std::size_t human_row_ = 0;
    bool credits_ = false, manual_ = false;
};
} // namespace boarder
