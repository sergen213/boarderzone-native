#pragma once
#include <functional>

class QWidget;

namespace boarder {
class Installation;
class MenuBackdrop;
enum class MenuSoundAction;
using SoundOptionsCuePlayer = std::function<void(MenuSoundAction)>;
void show_sound_options(QWidget* parent, const Installation& game, const MenuBackdrop& background, int still,
                        const SoundOptionsCuePlayer& play);
} // namespace boarder
