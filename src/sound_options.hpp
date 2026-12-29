#pragma once
#include <functional>

class QWidget;

namespace boarder {
class Installation;
class MenuBackdrop;
enum class MenuSoundAction;
using SoundOptionsCuePlayer = std::function<void(MenuSoundAction, float sample_master)>;
using SoundOptionsMusicMaster = std::function<void(float)>;
void show_sound_options(QWidget* parent, const Installation& game, const MenuBackdrop& background, int still,
                        const SoundOptionsCuePlayer& play, const SoundOptionsMusicMaster& set_music_master);
} // namespace boarder
