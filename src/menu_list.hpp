#pragma once
#include "menu_art.hpp"

namespace boarder {
class MenuList {
    const MenuSprite *normal_, *focus_;
    QPointF origin_;
    MenuListRows rows_;
    float width_;
    int hovered_ = -1;
public:
    MenuList(const Installation& game, const MenuSelectionControl& control, MenuSprites& sprites);
    QRectF bounds() const { return normal_->bounds(origin_); }
    int hit(QPointF point) const;
    void hover(int index) { hovered_ = index; }
    void select(int current, int count);
    void draw(QPainter& painter, const MenuFont& font, const std::vector<std::string>& names, bool focused) const;
};
} // namespace boarder
