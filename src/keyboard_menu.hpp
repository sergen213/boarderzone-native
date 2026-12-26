#pragma once
#include <functional>

class QWidget;

namespace boarder {
class Installation;
class MenuBackdrop;
using ControlCuePlayer = std::function<void(bool pressed)>;
void show_keyboard_menu(QWidget* parent, const Installation& game, const MenuBackdrop& background, int still,
                        const ControlCuePlayer& play);
} // namespace boarder
