#include "keyboard_bindings.hpp"
#include <QSettings>
#include <SDL3/SDL_keyboard.h>
#include <Qt>
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>
#ifdef __linux__
#include <linux/input-event-codes.h>
#endif

namespace boarder {
namespace {
constexpr auto variable = "BZ_KEYBOARD";
constexpr auto keyboard_key = "controls/keyboard";
constexpr int numpad(int key) { return key | int(Qt::KeypadModifier); }
constexpr unsigned xkb_offset = 8; // XKB's evdev keycodes start at the Linux key code plus 8.

int keypad_key(int qt_key, [[maybe_unused]] unsigned xkb_scan_code) {
    switch (qt_key) {
    case Qt::Key_Insert:   return numpad(Qt::Key_0);
    case Qt::Key_End:      return numpad(Qt::Key_1);
    case Qt::Key_Down:     return numpad(Qt::Key_2);
    case Qt::Key_PageDown: return numpad(Qt::Key_3);
    case Qt::Key_Left:     return numpad(Qt::Key_4);
    case Qt::Key_Clear:    return numpad(Qt::Key_5);
    case Qt::Key_Right:    return numpad(Qt::Key_6);
    case Qt::Key_Home:     return numpad(Qt::Key_7);
    case Qt::Key_Up:       return numpad(Qt::Key_8);
    case Qt::Key_PageUp:   return numpad(Qt::Key_9);
    case Qt::Key_Delete:
    case Qt::Key_Period:   return numpad(Qt::Key_Period);
#ifdef __linux__
    case Qt::Key_Comma:
        // Some layouts give the physical decimal key a comma symbol.
        // The separate keypad comma key is not the decimal key.
        if (xkb_scan_code == KEY_KPDOT + xkb_offset) return numpad(Qt::Key_Period);
        break;
#endif
    default:
        if (qt_key >= Qt::Key_0 && qt_key <= Qt::Key_9) return numpad(qt_key);
        break;
    }
    return qt_key;
}

SDL_Keycode modifier_side([[maybe_unused]] int qt_key, [[maybe_unused]] unsigned xkb_scan_code) {
#ifdef __linux__
    // Only known evdev positions that agree with Qt's modifier family.
    switch (xkb_scan_code) {
    case KEY_LEFTCTRL + xkb_offset:   if (qt_key == Qt::Key_Control) return SDLK_LCTRL; break;
    case KEY_RIGHTCTRL + xkb_offset:  if (qt_key == Qt::Key_Control) return SDLK_RCTRL; break;
    case KEY_LEFTSHIFT + xkb_offset:  if (qt_key == Qt::Key_Shift) return SDLK_LSHIFT; break;
    case KEY_RIGHTSHIFT + xkb_offset: if (qt_key == Qt::Key_Shift) return SDLK_RSHIFT; break;
    case KEY_LEFTALT + xkb_offset:    if (qt_key == Qt::Key_Alt) return SDLK_LALT; break;
    case KEY_RIGHTALT + xkb_offset:   if (qt_key == Qt::Key_Alt) return SDLK_RALT; break;
    }
#endif
    return SDLK_UNKNOWN;
}

// HMG_Cetsup's KC_ captions without the prefix, plus native-only aliases.
// Resolve the keys against SDL at event start.
constexpr KeyboardBindings::Key keys[]{
    // Defaults and captures without a known side take the first match.
    // Saved Cetsup names can also select just one side, as in host 40f710.
    {Qt::Key_Control, "CONTROL", SDLK_LCTRL, SDLK_RCTRL},
    {Qt::Key_Control, "L_CONTROL", SDLK_LCTRL}, {Qt::Key_Control, "R_CONTROL", SDLK_RCTRL},
    {Qt::Key_Shift, "SHIFT", SDLK_LSHIFT, SDLK_RSHIFT},
    {Qt::Key_Shift, "L_SHIFT", SDLK_LSHIFT}, {Qt::Key_Shift, "R_SHIFT", SDLK_RSHIFT},
    {Qt::Key_Alt, "ALT", SDLK_LALT, SDLK_RALT},
    {Qt::Key_Alt, "L_ALT", SDLK_LALT}, {Qt::Key_Alt, "R_ALT", SDLK_RALT},
    {Qt::Key_Left, "LEFT", SDLK_LEFT}, {Qt::Key_Right, "RIGHT", SDLK_RIGHT},
    {Qt::Key_Up, "UP", SDLK_UP}, {Qt::Key_Down, "DOWN", SDLK_DOWN},
    {Qt::Key_Space, "SPACE", SDLK_SPACE}, {Qt::Key_Tab, "TAB", SDLK_TAB},
    {Qt::Key_Return, "ENTER", SDLK_RETURN, SDLK_KP_ENTER},
    {Qt::Key_Backspace, "BACKSPACE", SDLK_BACKSPACE},
    {Qt::Key_CapsLock, "CAPSLOCK", SDLK_CAPSLOCK}, {Qt::Key_NumLock, "NUMLOCK", SDLK_NUMLOCKCLEAR},
    {Qt::Key_ScrollLock, "SCROLL", SDLK_SCROLLLOCK}, {Qt::Key_Print, "PRINT", SDLK_PRINTSCREEN},
    {Qt::Key_Pause, "PAUSE", SDLK_PAUSE}, {Qt::Key_Cancel, "BREAK", SDLK_CANCEL},
    {Qt::Key_Insert, "INSERT", SDLK_INSERT}, {Qt::Key_Delete, "DELETE", SDLK_DELETE},
    {Qt::Key_Home, "HOME", SDLK_HOME}, {Qt::Key_End, "END", SDLK_END},
    {Qt::Key_PageUp, "PGUP", SDLK_PAGEUP}, {Qt::Key_PageDown, "PGDOWN", SDLK_PAGEDOWN},
    {Qt::Key_Asterisk, "ASTERISK", SDLK_ASTERISK, SDLK_KP_MULTIPLY},
    {Qt::Key_Slash, "SLASH", SDLK_SLASH, SDLK_KP_DIVIDE},
    {Qt::Key_Minus, "MINUS", SDLK_MINUS, SDLK_KP_MINUS},
    {Qt::Key_Plus, "PLUS", SDLK_PLUS, SDLK_KP_PLUS},
    {Qt::Key_Period, "POINT", SDLK_PERIOD, SDLK_KP_PERIOD},
    {Qt::Key_Comma, "COMMA", SDLK_COMMA, SDLK_KP_COMMA},
    {Qt::Key_Colon, "COLON", SDLK_COLON}, {Qt::Key_Semicolon, "SEMICOLON", SDLK_SEMICOLON},
    {Qt::Key_A, "A", SDLK_A}, {Qt::Key_B, "B", SDLK_B}, {Qt::Key_C, "C", SDLK_C},
    {Qt::Key_D, "D", SDLK_D}, {Qt::Key_E, "E", SDLK_E}, {Qt::Key_F, "F", SDLK_F},
    {Qt::Key_G, "G", SDLK_G}, {Qt::Key_H, "H", SDLK_H}, {Qt::Key_I, "I", SDLK_I},
    {Qt::Key_J, "J", SDLK_J}, {Qt::Key_K, "K", SDLK_K}, {Qt::Key_L, "L", SDLK_L},
    {Qt::Key_M, "M", SDLK_M}, {Qt::Key_N, "N", SDLK_N}, {Qt::Key_O, "O", SDLK_O},
    {Qt::Key_P, "P", SDLK_P}, {Qt::Key_Q, "Q", SDLK_Q}, {Qt::Key_R, "R", SDLK_R},
    {Qt::Key_S, "S", SDLK_S}, {Qt::Key_T, "T", SDLK_T}, {Qt::Key_U, "U", SDLK_U},
    {Qt::Key_V, "V", SDLK_V}, {Qt::Key_W, "W", SDLK_W}, {Qt::Key_X, "X", SDLK_X},
    {Qt::Key_Y, "Y", SDLK_Y}, {Qt::Key_Z, "Z", SDLK_Z},
    {Qt::Key_0, "0", SDLK_0}, {Qt::Key_1, "1", SDLK_1}, {Qt::Key_2, "2", SDLK_2},
    {Qt::Key_3, "3", SDLK_3}, {Qt::Key_4, "4", SDLK_4}, {Qt::Key_5, "5", SDLK_5},
    {Qt::Key_6, "6", SDLK_6}, {Qt::Key_7, "7", SDLK_7}, {Qt::Key_8, "8", SDLK_8},
    {Qt::Key_9, "9", SDLK_9},
    {Qt::Key_F1, "F1", SDLK_F1}, {Qt::Key_F2, "F2", SDLK_F2}, {Qt::Key_F3, "F3", SDLK_F3},
    {Qt::Key_F4, "F4", SDLK_F4}, {Qt::Key_F5, "F5", SDLK_F5}, {Qt::Key_F6, "F6", SDLK_F6},
    {Qt::Key_F7, "F7", SDLK_F7}, {Qt::Key_F8, "F8", SDLK_F8}, {Qt::Key_F9, "F9", SDLK_F9},
    {Qt::Key_F10, "F10", SDLK_F10}, {Qt::Key_F11, "F11", SDLK_F11}, {Qt::Key_F12, "F12", SDLK_F12},
    {numpad(Qt::Key_0), "NUMPAD_0", SDLK_KP_0}, {numpad(Qt::Key_1), "NUMPAD_1", SDLK_KP_1},
    {numpad(Qt::Key_2), "NUMPAD_2", SDLK_KP_2}, {numpad(Qt::Key_3), "NUMPAD_3", SDLK_KP_3},
    {numpad(Qt::Key_4), "NUMPAD_4", SDLK_KP_4}, {numpad(Qt::Key_5), "NUMPAD_5", SDLK_KP_5},
    {numpad(Qt::Key_6), "NUMPAD_6", SDLK_KP_6}, {numpad(Qt::Key_7), "NUMPAD_7", SDLK_KP_7},
    {numpad(Qt::Key_8), "NUMPAD_8", SDLK_KP_8}, {numpad(Qt::Key_9), "NUMPAD_9", SDLK_KP_9},
    // Keep legacy POINT preferences; newly captured keypad decimal is physical.
    {numpad(Qt::Key_Period), "NUMPAD_POINT", SDLK_KP_PERIOD},
};

// US 448570 / EU 448560 in menu order, including the duplicate Control.
constexpr auto defaults = [] {
    constexpr int names[]{Qt::Key_Control, Qt::Key_Shift, Qt::Key_Alt, Qt::Key_Left,
                          Qt::Key_Right, Qt::Key_Up, Qt::Key_Down, Qt::Key_Control};
    std::array<const KeyboardBindings::Key*, KeyboardBindings::count> table{};
    for (int i = 0; i < KeyboardBindings::count; ++i)
        table[i] = std::ranges::find(keys, names[i], &KeyboardBindings::Key::qt_key);
    return table;
}();
} // namespace

bool KeyboardBindings::decode(std::string_view remaining) {
    for (int i = 0; i < count; ++i) {
        const auto comma = remaining.find(',');
        if ((comma == remaining.npos) != (i == count - 1)) return false;
        // Cetsup's Name_To_Code uses KC_ identifiers; the menu displays
        // and saves the same case-sensitive names without the prefix.
        auto name = remaining.substr(0, comma);
        if (name.starts_with("KC_")) name.remove_prefix(3);
        keys_[i] = std::ranges::find(keys, name, &Key::name);
        if (keys_[i] == std::end(keys)) return false;
        if (comma != remaining.npos) remaining.remove_prefix(comma + 1);
    }
    return true;
}

KeyboardBindings::KeyboardBindings() {
    if (const char* value = std::getenv(variable)) {
        session_only_ = true;
        if (decode(value)) return;
        std::cerr << "Invalid BZ_KEYBOARD: expected eight comma-separated key names; using default keys.\n";
    } else {
        // The original Control_Config.txt stores the device, not these keys.
        QSettings settings("boarderzone-native", "viewer");
        const auto saved = settings.value(keyboard_key);
        if (settings.status() != QSettings::NoError) {
            std::cerr << "Cannot read " << settings.fileName().toStdString() << "; using default keys.\n";
        } else if (saved.isValid()) {
            if (decode(saved.toString().toStdString())) return;
            std::cerr << "Invalid saved " << keyboard_key << " in " << settings.fileName().toStdString()
                      << ": expected eight comma-separated key names; using default keys.\n";
        }
    }

    keys_ = defaults;
}

const KeyboardBindings::Key& KeyboardBindings::default_key(int row) {
    return *defaults[row];
}

void KeyboardBindings::restore_defaults() {
    save(defaults);
}

bool KeyboardBindings::assign(int row, int qt_key, bool keypad, unsigned xkb_scan_code) {
    if (qt_key == Qt::Key_AltGr) qt_key = Qt::Key_Alt;
    if (qt_key == Qt::Key_Enter) qt_key = Qt::Key_Return;
    if (qt_key == Qt::Key_Backtab) qt_key = Qt::Key_Tab;
    if (keypad) qt_key = keypad_key(qt_key, xkb_scan_code);
    const auto side = modifier_side(qt_key, xkb_scan_code);
    const auto* key = std::ranges::find_if(keys, [&](const Key& candidate) {
        return candidate.qt_key == qt_key &&
               (!side || (candidate.code == side && !candidate.alternate));
    });
    if (key == std::end(keys)) return false;
    if (key == keys_[row]) return true;

    // Duplicate keys are intentional: Main_Menu 10016A50 only compares the edited row.
    auto edited = keys_;
    edited[row] = key;
    save(edited);
    return true;
}

void KeyboardBindings::save(const Table& table) {
    std::string encoded;
    for (int i = 0; i < count; ++i) {
        if (i) encoded += ',';
        encoded += table[i]->name;
    }
    if (session_only_) {
        if (setenv(variable, encoded.c_str(), 1)) throw std::runtime_error("Cannot set session keyboard controls");
    } else {
        QSettings settings("boarderzone-native", "viewer");
        settings.setValue(keyboard_key, QString::fromStdString(encoded));
        settings.sync();
        if (settings.status() != QSettings::NoError)
            throw std::runtime_error("Cannot save keyboard controls to " + settings.fileName().toStdString());
    }
    keys_ = table;
}

RideKeyboard::RideKeyboard() {
    if (const auto* timing = std::getenv("BZ_KEYBOARD_TIMING")) {
        const std::string_view mode(timing);
        if (mode != "Native" && mode != "Original")
            throw std::runtime_error("Expected Native or Original for BZ_KEYBOARD_TIMING");
        original_queue_ = mode == "Original";
    }
    resolve();
}

void RideKeyboard::resolve() {
    // Both hosts commit the menu at event start and poll the seven ride
    // actions independently, even when two rows share a key.
    for (int i = 0; i < Bindings::count; ++i) {
        const auto& key = bindings_[i];
        codes_[i] = {SDL_GetScancodeFromKey(key.code, nullptr),
                     key.alternate ? SDL_GetScancodeFromKey(key.alternate, nullptr) : SDL_SCANCODE_UNKNOWN};
    }
    synchronize();
}

void RideKeyboard::reset() {
    // 40fb70: restarting a race clears pending and held keys together.
    count_ = 0;
    resynchronize_at_.reset();
    held_.reset();
}

void RideKeyboard::synchronize() {
    synchronize(SDL_GetKeyboardState(nullptr));
}

void RideKeyboard::synchronize(const bool* keys) {
    reset();
    for (const auto [primary, alternate] : codes_) {
        if (primary) held_[primary] = keys[primary];
        if (alternate) held_[alternate] = keys[alternate];
    }
    // A release may already be in the snapshot, or never reach enqueue
    // while the menu has focus. Only still-held controls stay suppressed.
    consumed_ &= held_;
    held_ &= ~consumed_;
}

void RideKeyboard::consume(SDL_Scancode code) {
    if (!code) return;
    consumed_.set(code);
    held_.reset(code);
    const auto end = std::remove_if(pending_.begin(), pending_.begin() + count_,
                                    [code](const Edge& edge) { return edge.code == code; });
    count_ = end - pending_.begin();
}

void RideKeyboard::enqueue(const SDL_KeyboardEvent& key) {
    if (key.repeat || !key.scancode) return;
    if (consumed_[key.scancode]) {
        if (!key.down) consumed_.reset(key.scancode);
        return;
    }
    // 40f65b / 410950: a full keyboard buffer rejects the new edge.
    if (count_ == pending_.size()) {
        resynchronize_at_ = std::max(resynchronize_at_.value_or(0), key.timestamp);
        return;
    }
    pending_[count_++] = {key.timestamp, key.scancode, key.down};
}

RideActions RideKeyboard::actions(std::uint64_t deadline) {
    // SDL's snapshot includes the dropped edges. Don't read it during an
    // older catch-up tick, even if all accepted edges have been sampled.
    if (!count_ && resynchronize_at_ && *resynchronize_at_ <= deadline) synchronize();
    if (count_ && pending_[0].time <= deadline) {
        // 40f7a0: defer a second edge of the same key. The first future
        // timestamp the cursor visits stops the scan.
        std::bitset<SDL_SCANCODE_COUNT> delivered;
        std::size_t keep = 0;
        for (std::size_t i = 0; i < count_; ++i) {
            const auto& edge = pending_[i];
            if (edge.time > deadline) {
                std::move(pending_.begin() + i, pending_.begin() + count_, pending_.begin() + keep);
                keep += count_ - i;
                break;
            }
            if (delivered[edge.code]) {
                pending_[keep++] = edge;
            } else {
                delivered.set(edge.code);
                held_[edge.code] = edge.down;
                // B/E 40f93b erases the edge, then 40f9fc increments
                // the *returned* cursor. Even a different key is skipped.
                // Opt in: a release can overtake its press and stick a turn.
                if (original_queue_ && i + 1 < count_) pending_[keep++] = pending_[++i];
            }
        }
        count_ = keep;
    }
    const auto down = [&](Bindings::Row row) {
        const auto [primary, alternate] = codes_[row];
        return held_[primary] || held_[alternate];
    };
    return {.left = down(Bindings::left), .right = down(Bindings::right),
            .forward = down(Bindings::forward), .backward = down(Bindings::backward),
            .cant = down(Bindings::cant), .trick = down(Bindings::trick), .jump = down(Bindings::jump)};
}

bool RideKeyboard::physical_restart(const bool* held, bool riding_keys) const {
    if (!original_queue_ || !held[SDL_SCANCODE_F5]) return false;
    // Keep Menu and custom rider bindings ahead of the restart shortcut.
    return shortcut({.scancode = SDL_SCANCODE_F5, .key = SDLK_F5}, riding_keys) == SDLK_R;
}

SDL_Keycode RideKeyboard::shortcut(const SDL_KeyboardEvent& key, bool riding_keys) const {
    // Of the hosts' two back commands (453770/453760), only Escape is
    // reserved here. Backspace and native recovery (F3) can both be bound.
    if (key.key == SDLK_ESCAPE) return SDLK_ESCAPE;
    // Check Menu last so stock Control still jumps on either side.
    // Mouse handles all seven riding actions, but Menu is still a keyboard command.
    const int first = riding_keys ? Bindings::jump : Bindings::menu;
    for (int i = first; i < Bindings::count; ++i) {
        const auto [primary, alternate] = codes_[i];
        if (key.scancode && (key.scancode == primary || key.scancode == alternate))
            return i == Bindings::menu ? SDLK_ESCAPE : SDLK_UNKNOWN;
    }
    SDL_Keycode displaced;
    switch (key.key) {
    case SDLK_F1: displaced = SDLK_C; break;
    case SDLK_F2: displaced = SDLK_SPACE; break;
    case SDLK_F5: return SDLK_R;
    default: return key.key;
    }
    for (int i = first; i < Bindings::count; ++i)
        if (bindings_[i].code == displaced) return displaced;
    return key.key;
}
} // namespace boarder
