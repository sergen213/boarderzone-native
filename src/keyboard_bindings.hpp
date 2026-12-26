#pragma once
#include <SDL3/SDL_keycode.h>
#include <array>
#include <string_view>

namespace boarder {
// The menu edits eight rows. Only rows before menu are polled by a rider.
class KeyboardBindings {
public:
    enum Row { jump, cant, trick, left, right, forward, backward, menu, count };
    struct Key {
        int qt_key;
        std::string_view name;
        SDL_Keycode code, alternate = SDLK_UNKNOWN;
    };

    KeyboardBindings();
    const Key& operator[](int row) const { return *keys_[row]; }
    bool assign(int row, int qt_key, bool keypad);

private:
    bool decode(std::string_view remaining);
    std::array<const Key*, count> keys_;
    bool session_only_ = false;
};
} // namespace boarder
