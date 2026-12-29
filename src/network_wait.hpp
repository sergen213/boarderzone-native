#pragma once
#include "menu_list.hpp"
#include "network_session.hpp"

namespace boarder {
class NetworkWait {
public:
    NetworkWait(const Installation& game, MenuFont& font, MenuSprites& sprites, const MenuStrings& strings,
                const NetworkOptions& setup);
    const MenuSelectionPage& page() const { return page_; }
    bool refresh(const LobbyState& state, std::uint16_t port, bool can_start, bool ready_pending);
    int initial_focus() const { return can_ready_ ? ready_ : back_; }
    int hit(QPointF point) const;
    int navigate(int from, int dx, int dy) const;
    QRectF focus_bounds(int index) const;
    void draw(QPainter& painter, int focus, double seconds, bool reduce_motion) const;

    enum class Action { back, ready, start };
    Action choose(int index) const; // only for an enabled button

private:
    bool enabled(int index) const;
    MenuFont& font_;
    const MenuSprites& sprites_;
    MenuSelectionPage page_;
    int joined_, results_, back_, start_, ready_;
    MenuList players_;
    bool can_start_ = false, can_ready_ = false, live_ = false;
    std::string address_, endpoint_, course_, rules_;
    RaceRules race_;
    std::uint16_t port_ = 0;
    std::vector<LobbySeat> seats_;
    int local_ = -1;
    std::vector<std::string> names_, status_;
};
} // namespace boarder
