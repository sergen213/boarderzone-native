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
    static const Key& default_key(int row);
    void restore_defaults();
    const Key& operator[](int row) const { return *keys_[row]; }
    // xkb_scan_code is nonzero only for an XKB-backed native key event.
    bool assign(int row, int qt_key, bool keypad, unsigned xkb_scan_code = 0);

private:
    using Table = std::array<const Key*, count>;
    bool decode(std::string_view remaining);
    void save(const Table& table);
    Table keys_;
    bool session_only_ = false;
};

class RideKeyboard {
public:
    RideKeyboard();
    bool original_timing() const { return original_queue_; }
    void resolve();
    void reset();
    void synchronize();
    void synchronize(const bool* keys);
    // Keep a physical menu press out of riding actions until release.
    void consume(SDL_Scancode code);
    void enqueue(const SDL_KeyboardEvent& key);
    RideActions actions(std::uint64_t deadline);
    SDL_Keycode shortcut(const SDL_KeyboardEvent& key, bool riding_keys = true) const;
    bool physical_restart(const bool* held, bool riding_keys = true) const;

private:
    using Bindings = KeyboardBindings;
    struct Codes { SDL_Scancode primary, alternate; };
    struct Edge { std::uint64_t time; SDL_Scancode code; bool down; };

    const Bindings bindings_;
    bool original_queue_ = false;
    std::array<Codes, Bindings::count> codes_;
    std::bitset<SDL_SCANCODE_COUNT> held_;
    std::bitset<SDL_SCANCODE_COUNT> consumed_;
    std::array<Edge, 128> pending_;
    std::size_t count_ = 0;
    std::optional<std::uint64_t> resynchronize_at_;
};
} // namespace boarder
