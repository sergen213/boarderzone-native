#pragma once

class QWidget;

namespace boarder {
class Installation;
class MenuBackdrop;
void show_sound_options(QWidget* parent, const Installation& game, const MenuBackdrop& background, int still);
} // namespace boarder
