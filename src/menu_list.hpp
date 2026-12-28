#pragma once
#include "menu_art.hpp"

namespace boarder {
class MenuList {
    const MenuSprite *normal_, *focus_;
    QPointF origin_;
    MenuListRows rows_;
    float width_;
public:
    MenuList(const Installation& game, const MenuSelectionControl& control, MenuSprites& sprites);
    QRectF bounds() const { return normal_->bounds(origin_); }
    int hit(QPointF point) const;
    int selected() const { return rows_.selected; }
    bool contains(int index) const { return rows_.contains(index); }
    void hover(int index) { rows_.hover(index); }
    void select(int current, int count) { rows_.select(current, count); }
    void replace(int current, int count) { rows_.replace(current, count); }
    bool press(int index) { return rows_.press(index); }
    bool step(int from, bool forward) { return rows_.step(from, forward); }
    void cycle(bool forward) { rows_.cycle(forward); }
    void draw(QPainter& painter, const MenuFont& font, const std::vector<std::string>& names, bool focused) const;
};
} // namespace boarder
