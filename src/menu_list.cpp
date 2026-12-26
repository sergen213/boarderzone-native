#include "menu_list.hpp"
#include <cmath>
#include <stdexcept>

namespace boarder {
MenuList::MenuList(const Installation& game, const MenuSelectionControl& control, MenuSprites& sprites)
    : origin_(control.position.x, control.position.y) {
    if (!sprites.contains(control.mesh)) load_menu_sprites(sprites, game, control.mesh);
    normal_ = &sprites.at(control.mesh);
    focus_ = &sprites.at(control.mesh + "_focus");
    rows_ = control.list_rows(normal_->image.height());
    // Reserve the horizontal drift of the rows within the slanted plate.
    width_ = float(bounds().width() - std::abs(rows_.step_x) * (rows_.capacity - 1));
    if (!(width_ > 0)) throw std::runtime_error("No room for list items: " + control.id);
}

void MenuList::select(int current, int count) {
    const int first = rows_.first;
    rows_.select(current, count);
    if (first != rows_.first) hovered_ = -1;
}

int MenuList::hit(QPointF point) const {
    const auto plate = bounds();
    return plate.contains(point) ? rows_.hit(point.y() - plate.top()) : -1;
}

void MenuList::draw(QPainter& painter, const MenuFont& font, const std::vector<std::string>& names,
                      bool focused) const {
    (focused ? focus_ : normal_)->draw(painter, origin_);
    if (!rows_.visible) return;
    const auto plate = bounds();
    const QPointF step(rows_.step_x, rows_.step_y);
    painter.save();
    painter.setClipRect(plate, Qt::IntersectClip);
    const auto opacity = painter.opacity();
    for (int row = 0; row < rows_.visible; ++row) {
        const int index = rows_.first + row;
        const bool selected = index == rows_.selected;
        // Main_Menu 10015150: selection stays amber; a different focused
        // line gets the full-intensity white mode instead of normal white.
        painter.setOpacity(opacity * (focused && hovered_ == index && !selected ? 1. : .8));
        font.draw(painter, plate.topLeft() + row * step, names.at(index), 1, width_, selected);
    }
    painter.restore();
}
} // namespace boarder
