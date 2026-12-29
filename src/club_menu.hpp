#pragma once
#include "championship.hpp"
#include "menu_results.hpp"
#include <array>
#include <memory>
#include <optional>

namespace boarder {
class ClubSession;

class ClubMenu {
public:
    ClubMenu(const Installation& game, MenuFont& font, MenuSprites& sprites, const MenuStrings& strings,
             const Championship& profile, Discipline discipline);
    const MenuSelectionPage& page() const { return panels_[screen_].layout; }
    int initial_focus() const { return panels_[screen_].focus; }
    int navigate(int from, int dx, int dy) const;
    int hit(QPointF point) const;
    QRectF focus_bounds(int index) const;
    void draw(QPainter& painter, int focus, double seconds, bool reduce_motion) const;
    bool animated() const { return screen_ == club && ranking_->scrolling(); }
    bool scroll(int direction) { return screen_ == club && ranking_->scroll(direction); }

    enum class Action { page, quit, load, save, equip, practice, qualify_time, qualify_pipe, qualify_air,
                        skip, race, compete };
    Action choose(int index);
    Action back();
    void qualification();

private:
    enum Screen { club, disk, methods };
    struct Choice {
        Action action = Action::page;
        Screen target = club;
        bool enabled = false;
    };
    struct Panel {
        MenuSelectionPage layout;
        std::vector<Choice> choices;
        int focus = -1;
        void bind(std::string_view id, Action action, Screen target = club, bool enabled = true);
    };
    const MenuFont& font_;
    const MenuSprites& sprites_;
    QPointF label_offset_;
    float ranking_left_ = 0;
    std::array<Panel, 3> panels_;
    Screen screen_ = club;
    std::optional<MenuResults> ranking_;
};

struct ClubResume {
    enum class Target { club, race, players, home };
    std::unique_ptr<ClubMenu> menu;
    Target target;
};

ClubResume resume_club(const Installation& game, MenuFont& font, MenuSprites& sprites,
                       const MenuStrings& strings, ClubSession& session, const QString& next_action);
} // namespace boarder
