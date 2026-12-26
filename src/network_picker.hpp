#pragma once
#include "menu_list.hpp"
#include "network_session.hpp"
#include <optional>

namespace boarder {
class NetworkPicker {
public:
    enum class Action { update, back, settings, discover, proceed };
    NetworkPicker(const Installation& game, MenuFont& font, MenuSprites& sprites, const MenuStrings& strings,
                  const NetworkOptions& options);
    const MenuSelectionPage& page() const { return page_; }
    int initial_focus() const { return forward_; }
    int hit(QPointF point) const;
    void hover(int index);
    int navigate(int from, int dx, int dy) const;
    QRectF focus_bounds(int index) const;
    void draw(QPainter& painter, int focus, double seconds, bool reduce_motion) const;
    Action choose(int index, NetworkOptions& options);
    void discovered(std::vector<ListedRace> races);

private:
    MenuFont& font_;
    const MenuSprites& sprites_;
    MenuSelectionPage page_;
    std::optional<MenuList> list_;
    int list_index_ = -1, forward_ = -1, selected_ = 0;
    QPointF label_offset_;
    bool host_;
    std::string direct_address_, visibility_;
    std::uint16_t direct_port_;
    std::vector<ListedRace> races_;
    std::vector<std::string> labels_, details_;
    int row_start() const { return int(page_.controls.size()); }
    bool is_row(int index) const { return index >= row_start() && index < row_start() + int(labels_.size()); }
    void select(int row);
};
} // namespace boarder
