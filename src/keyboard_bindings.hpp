#pragma once
#include "movement.hpp"
#include <SDL3/SDL_events.h>
#include <array>
#include <bitset>
#include <optional>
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
    // xkb_scan_code is nonzero only for an XKB-backed native key event.
    bool assign(int row, int qt_key, bool keypad, unsigned xkb_scan_code = 0);

private:
    bool decode(std::string_view remaining);
    std::array<const Key*, count> keys_;
    bool session_only_ = false;
};

class RideKeyboard {
public:
    RideKeyboard() { resolve(); }
    void resolve();
    void reset();
    void synchronize();
    void enqueue(const SDL_KeyboardEvent& key);
    RideActions actions(std::uint64_t deadline);
    SDL_Keycode shortcut(const SDL_KeyboardEvent& key) const;

private:
    using Bindings = KeyboardBindings;
    struct Codes { SDL_Scancode primary, alternate; };
    struct Edge { std::uint64_t time; SDL_Scancode code; bool down; };

    const Bindings bindings_;
    std::array<Codes, Bindings::menu> codes_;
    std::bitset<SDL_SCANCODE_COUNT> held_;
    std::array<Edge, 128> pending_;
    std::size_t count_ = 0;
    std::optional<std::uint64_t> resynchronize_at_;
};
} // namespace boarder
