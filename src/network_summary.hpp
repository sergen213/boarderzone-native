#pragma once
#include "menu_results.hpp"
#include "race_link.hpp"
#include <array>
#include <optional>

namespace boarder {
struct LobbyState;

// No round index selects the totals, in the order supplied by run_network_game.
struct NetworkStandings {
    NetworkStandings(const MenuStrings& strings, const nlohmann::json& report, unsigned local_lane,
                     std::optional<std::size_t> round = {});
    std::string subtitle;
    std::vector<std::vector<std::string>> rows;
    std::size_t human_row = 0;

private:
    friend class NetworkSummary;
    std::array<unsigned, max_race_players> lanes_{}; // Data rows only, in starting-lane coordinates.
    bool retain_lanes(unsigned visible, bool detail);
};

class NetworkSummary {
public:
    NetworkSummary(const Installation& game, MenuFont& font, MenuSprites& sprites, const MenuStrings& strings,
                   const nlohmann::json& report, unsigned local_lane);
    const MenuSelectionPage& page() const { return panel().layout; }
    int initial_focus() const { return panel().ok; }
    int hit(QPointF point) const;
    int navigate(int from, int dx, int dy) const;
    QRectF focus_bounds(int index) const;
    void draw(QPainter& painter, int focus, double seconds, bool reduce_motion) const;
    bool choose(int index);
    bool back();
    bool refresh_roster(const LobbyState& lobby);

private:
    struct Panel {
        MenuSelectionPage layout;
        int ok = -1, back = -1;
    } round_, total_;
    struct Sheet {
        NetworkStandings standings;
        MenuResults table;
    };
    MenuFont& font_;
    const MenuSprites& sprites_;
    MenuSelectionControl table_;
    std::string review_label_;
    std::optional<std::array<std::string, max_race_players>> live_names_; // Names indexed by starting lane.
    std::vector<Sheet> sheets_; // Chronological races followed by totals.
    std::size_t current_ = 0;
    bool totals() const { return current_ + 1 == sheets_.size(); }
    const Panel& panel() const { return totals() ? total_ : round_; }
    void select(std::size_t index);
};
} // namespace boarder
