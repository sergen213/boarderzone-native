#include "keyboard_bindings.hpp"
#include <QCoreApplication>
#include <QProcess>
#include <QSettings>
#include <QTemporaryDir>
#include <Qt>
#include <array>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace {
using Keys = boarder::KeyboardBindings;

void check(bool condition, const char* why) {
    if (!condition) throw std::logic_error(why);
}

void expect_defaults(const Keys& keys) {
    constexpr SDL_Keycode defaults[]{SDLK_LCTRL, SDLK_LSHIFT, SDLK_LALT, SDLK_LEFT,
                                     SDLK_RIGHT, SDLK_UP, SDLK_DOWN, SDLK_LCTRL};
    for (int i = 0; i < Keys::count; ++i)
        check(keys[i].code == defaults[i], "Invalid or missing table did not restore all eight original keys");
}

void expect_saved() {
    const Keys keys;
    check(keys[Keys::jump].code == SDLK_SPACE && keys[Keys::cant].code == SDLK_SPACE,
          "Saving a duplicate binding displaced another action");
    check(keys[Keys::forward].code == SDLK_KP_8, "Keypad direction became a number-row key");
    check(keys[Keys::menu].code == SDLK_RETURN && keys[Keys::menu].alternate == SDLK_KP_ENTER,
          "Menu row did not retain the Enter binding");
}

void preferences() {
    Keys keys;
    expect_defaults(keys);
    check(keys.assign(Keys::jump, Qt::Key_Space, false) && keys.assign(Keys::cant, Qt::Key_Space, false) &&
          keys.assign(Keys::forward, Qt::Key_8, true) && keys.assign(Keys::menu, Qt::Key_Enter, true),
          "Cannot edit keyboard bindings");
    check(!keys.assign(Keys::jump, Qt::Key_Escape, false), "Bound the cancel key");
    check(!std::getenv("BZ_KEYBOARD"), "Saved keyboard bindings leaked into the environment");
    check(QProcess::execute(QCoreApplication::applicationFilePath(), {"--read"}) == 0,
          "New process could not read the menu's saved bindings");

    check(!setenv("BZ_KEYBOARD", "Q,W,E,A,D,8,2,TAB", 1), "Cannot set keyboard override");
    Keys session;
    check(session[Keys::jump].code == SDLK_Q && session[Keys::forward].code == SDLK_8,
          "Saved controls took precedence over the session override");
    check(session.assign(Keys::menu, Qt::Key_Backtab, false) && session.assign(Keys::left, Qt::Key_Q, false),
          "Cannot edit session bindings");
    const Keys edited;
    check(edited[Keys::jump].code == SDLK_Q && edited[Keys::left].code == SDLK_Q &&
          edited[Keys::menu].code == SDLK_TAB, "Session edits did not reach the next reader");
    session.restore_defaults();
    expect_defaults(session);
    expect_defaults(Keys{});
    check(!setenv("BZ_KEYBOARD", "A,B,C,D,E,F,G,INVALID", 1), "Cannot set malformed keyboard override");
    Keys malformed;
    expect_defaults(malformed);
    check(malformed.assign(Keys::jump, Qt::Key_J, false), "Cannot repair malformed session table");
    unsetenv("BZ_KEYBOARD");
    expect_saved();
    keys.restore_defaults();
    expect_defaults(keys);
    expect_defaults(Keys{});
    check(!std::getenv("BZ_KEYBOARD"), "Restoring persistent defaults created a session override");
}

void original_queue() {
    check(!setenv("BZ_KEYBOARD", "CONTROL,SHIFT,ALT,LEFT,RIGHT,UP,DOWN,CONTROL", 1) &&
          !setenv("BZ_KEYBOARD_TIMING", "Original", 1), "Cannot select original keyboard timing");
    boarder::RideKeyboard original;
    check(!unsetenv("BZ_KEYBOARD_TIMING"), "Cannot restore native keyboard timing");
    boarder::RideKeyboard native;
    const auto send = [&](SDL_Scancode code, bool down, std::uint64_t time) {
        SDL_KeyboardEvent key{};
        key.scancode = code;
        key.down = down;
        key.timestamp = time;
        original.enqueue(key);
        native.enqueue(key);
    };

    // US Practice 40f8e2 -> 40e3ea: six due edges A..F, delivered
    // A,C,E then B,F then D. The skipped Left press outlives its release.
    for (bool down : {true, false})
        for (auto code : {SDL_SCANCODE_LCTRL, SDL_SCANCODE_LEFT, SDL_SCANCODE_RIGHT}) send(code, down, 10);
    using boarder::RideActions;
    check(original.actions(10) == RideActions{.right = true, .jump = true} &&
          original.actions(20) == RideActions{.left = true, .jump = true} &&
          original.actions(30) == RideActions{.left = true} &&
          original.actions(40) == RideActions{.left = true}, "Original chord no longer matches the rider polls");
    check(native.actions(10) == RideActions{.left = true, .right = true, .jump = true} &&
          native.actions(20) == RideActions{}, "A quick chord left a native riding key held");

    original.reset();
    send(SDL_SCANCODE_UP, true, 50);
    send(SDL_SCANCODE_RIGHT, true, 80);
    send(SDL_SCANCODE_DOWN, true, 50);
    check(original.actions(50) == RideActions{.forward = true, .backward = true} &&
          original.actions(79) == RideActions{.forward = true, .backward = true} &&
          original.actions(80).right, "Skipped timestamp stopped the scan or lost its own deadline");
    unsetenv("BZ_KEYBOARD");
}

void timed_edges() {
    check(!setenv("BZ_KEYBOARD", "CONTROL,SHIFT,ALT,LEFT,RIGHT,UP,DOWN,CONTROL", 1),
          "Cannot set keyboard fixture");
    boarder::RideKeyboard keyboard;
    const auto edge = [&](std::uint64_t time, SDL_Scancode code, bool down, bool repeat = false) {
        SDL_KeyboardEvent event{};
        event.timestamp = time;
        event.scancode = code;
        event.down = down;
        event.repeat = repeat;
        keyboard.enqueue(event);
    };

    edge(10, SDL_SCANCODE_LCTRL, true);
    edge(10, SDL_SCANCODE_LCTRL, true, true);
    edge(10, SDL_SCANCODE_LCTRL, false);
    edge(10, SDL_SCANCODE_LEFT, true);
    edge(30, SDL_SCANCODE_LEFT, false);
    check(keyboard.actions(9) == boarder::RideActions{}, "A future key affected an earlier dispatch");
    const auto tap = keyboard.actions(10);
    check(tap.jump && tap.left, "Same-tick release swallowed a tap or blocked another key");
    const auto held = keyboard.actions(20);
    check(!held.jump && held.left, "Repeat postponed release or a future edge arrived early");
    check(keyboard.actions(30) == boarder::RideActions{}, "Release missed its exact deadline");

    edge(40, SDL_SCANCODE_RCTRL, true);
    edge(40, SDL_SCANCODE_RCTRL, false);
    edge(40, SDL_SCANCODE_LCTRL, true);
    check(keyboard.actions(40).jump && keyboard.actions(50).jump, "Modifier sides shared an edge budget");
    edge(60, SDL_SCANCODE_LCTRL, false);
    edge(60, SDL_SCANCODE_RCTRL, true);
    check(keyboard.actions(60).jump, "Switching modifier sides interrupted a hold");
    edge(70, SDL_SCANCODE_LCTRL, true);
    keyboard.reset();
    check(!keyboard.actions(70).jump, "Restart retained a held or queued jump");
    edge(70, SDL_SCANCODE_LCTRL, true);
    check(keyboard.actions(70).jump, "Restart prevented a fresh press");
    edge(80, SDL_SCANCODE_UP, true);
    keyboard.synchronize();
    check(keyboard.actions(100) == boarder::RideActions{}, "Paused input survived resynchronization");

    edge(150, SDL_SCANCODE_LEFT, true);
    edge(120, SDL_SCANCODE_RIGHT, true);
    check(!keyboard.actions(140).right, "Input overtook a future queue head");
    const auto both = keyboard.actions(150);
    check(both.left && both.right, "Queue lost an edge after a timestamp reversal");
    keyboard.synchronize();
    edge(159, SDL_SCANCODE_RCTRL, true);
    check(keyboard.actions(159).jump, "The overflow fixture did not hold the alternate Control key");
    // Fill the buffer with quick transitions that fit in fewer than the
    // 20 catch-up dispatches, leaving the dropped events in the skipped time.
    for (int i = 0; i < 16; ++i) {
        for (auto code : {SDL_SCANCODE_UP, SDL_SCANCODE_LEFT, SDL_SCANCODE_RIGHT, SDL_SCANCODE_RSHIFT,
                          SDL_SCANCODE_LALT, SDL_SCANCODE_A, SDL_SCANCODE_S, SDL_SCANCODE_D})
            edge(160, code, i % 2 == 0);
    }
    edge(400, SDL_SCANCODE_RCTRL, false);
    edge(350, SDL_SCANCODE_DOWN, true);
    for (int i = 0; i < 16; ++i) {
        const bool down = i % 2 == 0;
        check(keyboard.actions(160 + i) ==
              boarder::RideActions{.left = down, .right = down, .forward = down, .cant = down, .trick = down, .jump = true},
              "Overflow displaced an accepted edge or released an unrelated key");
    }
    for (const auto deadline : {176, 399})
        check(keyboard.actions(deadline) == boarder::RideActions{.jump = true},
              "A dropped future release leaked the physical snapshot into a catch-up tick");
    check(keyboard.actions(400) == boarder::RideActions{}, "Overflow recovery missed the final dropped edge's deadline");
    unsetenv("BZ_KEYBOARD");
}

void continue_key_edges() {
    using boarder::RideActions;
    constexpr struct {
        const char* bindings;
        SDL_Scancode activation;
        RideActions fresh;
    } cases[]{
        {"CONTROL,SHIFT,ALT,LEFT,RIGHT,UP,DOWN,CONTROL", SDL_SCANCODE_LCTRL, {.jump = true}},
        {"CONTROL,SHIFT,ALT,LEFT,RIGHT,UP,DOWN,CONTROL", SDL_SCANCODE_RCTRL, {.jump = true}},
        {"SPACE,SHIFT,ENTER,LEFT,RIGHT,UP,DOWN,CONTROL", SDL_SCANCODE_RETURN, {.trick = true}},
        {"SPACE,SHIFT,ENTER,LEFT,RIGHT,UP,DOWN,CONTROL", SDL_SCANCODE_KP_ENTER, {.trick = true}},
        {"SPACE,SHIFT,SPACE,LEFT,RIGHT,UP,DOWN,CONTROL", SDL_SCANCODE_SPACE, {.trick = true, .jump = true}},
    };
    for (const auto& [bindings, activation, fresh] : cases) {
        check(!setenv("BZ_KEYBOARD", bindings, 1), "Cannot set Continue fixture");
        boarder::RideKeyboard keyboard;
        std::array<bool, SDL_SCANCODE_COUNT> keys{};
        keys[activation] = true;
        keyboard.synchronize(keys.data());
        check(keyboard.actions(10) == fresh, "Continue fixture did not hold the riding action");

        keyboard.consume(activation);
        if (activation == SDL_SCANCODE_LCTRL) {
            keys[SDL_SCANCODE_RCTRL] = true;
            keyboard.synchronize(keys.data());
            check(keyboard.actions(15) == fresh, "Consuming left Control also disabled right Control");
            keys[SDL_SCANCODE_RCTRL] = false;
        }
        keys[SDL_SCANCODE_LEFT] = true;
        keyboard.synchronize(keys.data());
        const RideActions steering{.left = true};
        check(keyboard.actions(20) == steering && keyboard.actions(30) == steering,
              "Continue maintained a riding action or swallowed unrelated steering");

        // Focus loss or Auto switching to a pad stops keyboard sampling.
        keyboard.reset();
        keyboard.synchronize(keys.data());
        SDL_KeyboardEvent key{};
        key.scancode = activation;
        key.timestamp = 40;
        key.down = true;
        keyboard.enqueue(key);
        check(keyboard.actions(40) == steering, "Returning to keyboard resurrected a held Continue key");

        key.timestamp = 50;
        key.down = false;
        keyboard.enqueue(key);
        check(keyboard.actions(50) == steering, "Releasing Continue triggered a riding action");
        key.timestamp = 60;
        key.down = true;
        keyboard.enqueue(key);
        auto resumed = fresh;
        resumed.left = true;
        check(keyboard.actions(60) == resumed, "Continue blocked a fresh press after release");

        // A release while unfocused may only be observed in the next snapshot.
        keyboard.consume(activation);
        keyboard.reset();
        keys[activation] = false;
        keyboard.synchronize(keys.data());
        key.timestamp = 70;
        keyboard.enqueue(key);
        check(keyboard.actions(70) == resumed, "Missed key-up left the riding action disabled after focus gain");
    }
    unsetenv("BZ_KEYBOARD");
}

boarder::RideActions press(boarder::RideKeyboard& keyboard, SDL_Scancode code) {
    keyboard.reset();
    SDL_KeyboardEvent event{};
    event.scancode = code;
    event.down = true;
    keyboard.enqueue(event);
    return keyboard.actions(0);
}

void keypad_aliases() {
    check(!setenv("BZ_KEYBOARD", "A,B,C,D,E,F,G,H", 1), "Cannot set keypad capture fixture");
    constexpr struct {
        int key;
        SDL_Scancode keypad, dedicated;
    } aliases[]{
        {Qt::Key_Insert,   SDL_SCANCODE_KP_0, SDL_SCANCODE_INSERT},
        {Qt::Key_End,      SDL_SCANCODE_KP_1, SDL_SCANCODE_END},
        {Qt::Key_Down,     SDL_SCANCODE_KP_2, SDL_SCANCODE_DOWN},
        {Qt::Key_PageDown, SDL_SCANCODE_KP_3, SDL_SCANCODE_PAGEDOWN},
        {Qt::Key_Left,     SDL_SCANCODE_KP_4, SDL_SCANCODE_LEFT},
        {Qt::Key_Clear,    SDL_SCANCODE_KP_5, SDL_SCANCODE_UNKNOWN},
        {Qt::Key_Right,    SDL_SCANCODE_KP_6, SDL_SCANCODE_RIGHT},
        {Qt::Key_Home,     SDL_SCANCODE_KP_7, SDL_SCANCODE_HOME},
        {Qt::Key_Up,       SDL_SCANCODE_KP_8, SDL_SCANCODE_UP},
        {Qt::Key_PageUp,   SDL_SCANCODE_KP_9, SDL_SCANCODE_PAGEUP},
        {Qt::Key_Delete,   SDL_SCANCODE_KP_PERIOD, SDL_SCANCODE_DELETE},
        {Qt::Key_Period,   SDL_SCANCODE_KP_PERIOD, SDL_SCANCODE_UNKNOWN},
    };
    Keys keys;
    for (const auto [key, keypad, dedicated] : aliases) {
        check(keys.assign(Keys::jump, key, true), "Cannot bind a keypad alias");
        boarder::RideKeyboard keypad_binding;
        check(press(keypad_binding, keypad).jump && !press(keypad_binding, dedicated).jump &&
              !press(keypad_binding, SDL_SCANCODE_PERIOD).jump,
              "A captured keypad key responded to the wrong physical key");
        if (dedicated) {
            check(keys.assign(Keys::jump, key, false), "Cannot bind a dedicated navigation key");
            boarder::RideKeyboard navigation_binding;
            check(press(navigation_binding, dedicated).jump && !press(navigation_binding, keypad).jump,
                  "A dedicated navigation key was mistaken for a keypad alias");
        }
    }
#ifdef __linux__
    check(keys.assign(Keys::jump, Qt::Key_Comma, true, 91), "Cannot bind a localized keypad decimal");
    boarder::RideKeyboard localized;
    check(press(localized, SDL_SCANCODE_KP_PERIOD).jump && !press(localized, SDL_SCANCODE_COMMA).jump &&
          !press(localized, SDL_SCANCODE_KP_COMMA).jump, "A localized keypad decimal was bound as a comma");
#endif
    unsetenv("BZ_KEYBOARD");
}

void modifier_sides() {
    check(!setenv("BZ_KEYBOARD", "KC_L_CONTROL,R_CONTROL,KC_CONTROL,L_SHIFT,KC_R_SHIFT,L_ALT,KC_R_ALT,KC_TAB", 1),
          "Cannot set side-specific bindings");
    Keys keys;
    check(keys[Keys::jump].name == "L_CONTROL" && keys[Keys::menu].name == "TAB",
          "Menu displayed the internal key prefix");
    boarder::RideKeyboard keyboard;
    using boarder::RideActions;
    check(press(keyboard, SDL_SCANCODE_LCTRL) == RideActions{.trick = true, .jump = true} &&
          press(keyboard, SDL_SCANCODE_RCTRL) == RideActions{.cant = true, .trick = true},
          "Side-specific Control and either-side Control did not overlap correctly");
    check(press(keyboard, SDL_SCANCODE_LSHIFT) == RideActions{.left = true} &&
          press(keyboard, SDL_SCANCODE_RSHIFT) == RideActions{.right = true},
          "Left and right Shift were not independent");
    check(press(keyboard, SDL_SCANCODE_LALT) == RideActions{.forward = true} &&
          press(keyboard, SDL_SCANCODE_RALT) == RideActions{.backward = true},
          "Left and right Alt were not independent");

    // Missing and mismatched native codes must not narrow the binding.
    check(keys.assign(Keys::jump, Qt::Key_Control, false) && keys.assign(Keys::left, Qt::Key_Shift, false, 105) &&
          keys.assign(Keys::forward, Qt::Key_AltGr, false), "Cannot restore either-side modifiers");
    const Keys edited;
    check(edited[Keys::jump].alternate == SDLK_RCTRL && edited[Keys::left].alternate == SDLK_RSHIFT &&
          edited[Keys::forward].alternate == SDLK_RALT, "Qt capture selected a single modifier side");
    check(edited[Keys::cant].name == "R_CONTROL" && edited[Keys::right].name == "R_SHIFT" &&
          edited[Keys::backward].name == "R_ALT", "Generic assignments displaced existing side bindings");
    unsetenv("BZ_KEYBOARD");
}

#ifdef __linux__
void capture_modifier_sides() {
    check(!setenv("BZ_KEYBOARD", "A,B,C,D,E,F,G,H", 1), "Cannot set modifier capture fixture");
    constexpr struct {
        int key;
        unsigned scan;
        SDL_Scancode expected, opposite;
    } sides[]{
        {Qt::Key_Control,  37, SDL_SCANCODE_LCTRL,  SDL_SCANCODE_RCTRL},
        {Qt::Key_Control, 105, SDL_SCANCODE_RCTRL,  SDL_SCANCODE_LCTRL},
        {Qt::Key_Shift,    50, SDL_SCANCODE_LSHIFT, SDL_SCANCODE_RSHIFT},
        {Qt::Key_Shift,    62, SDL_SCANCODE_RSHIFT, SDL_SCANCODE_LSHIFT},
        {Qt::Key_Alt,      64, SDL_SCANCODE_LALT,   SDL_SCANCODE_RALT},
        {Qt::Key_AltGr,   108, SDL_SCANCODE_RALT,   SDL_SCANCODE_LALT},
    };
    Keys keys;
    for (const auto [key, scan, expected, opposite] : sides) {
        check(keys.assign(Keys::jump, key, false, scan), "Cannot bind a physical modifier");
        boarder::RideKeyboard keyboard;
        check(press(keyboard, expected).jump && !press(keyboard, opposite).jump,
              "Capture lost left/right modifier identity");
    }
    unsetenv("BZ_KEYBOARD");
}
#endif

void menu_shortcuts() {
    check(!setenv("BZ_KEYBOARD", "CONTROL,SHIFT,ALT,LEFT,RIGHT,UP,DOWN,CONTROL", 1),
          "Cannot set Menu fixture");
    const auto shortcut = [](const boarder::RideKeyboard& keyboard, SDL_Scancode scan, SDL_Keycode code) {
        SDL_KeyboardEvent event{};
        event.scancode = scan;
        event.key = code;
        event.down = true;
        return keyboard.shortcut(event);
    };
    boarder::RideKeyboard stock;
    check(shortcut(stock, SDL_SCANCODE_LCTRL, SDLK_LCTRL) == SDLK_UNKNOWN &&
          shortcut(stock, SDL_SCANCODE_RCTRL, SDLK_RCTRL) == SDLK_UNKNOWN,
          "Default Menu stole Jump");
    Keys keys;
    check(keys.assign(Keys::jump, Qt::Key_Space, false), "Cannot move Jump off Control");
    boarder::RideKeyboard moved;
    check(shortcut(moved, SDL_SCANCODE_RCTRL, SDLK_RCTRL) == SDLK_ESCAPE,
          "Menu did not use the alternate Control after Jump moved");
    check(keys.assign(Keys::menu, Qt::Key_R, false), "Cannot bind Menu to restart");
    boarder::RideKeyboard mouse;
    SDL_KeyboardEvent key{};
    key.scancode = SDL_SCANCODE_R;
    key.key = SDLK_R;
    check(mouse.shortcut(key, false) == SDLK_ESCAPE, "Mouse riding ignored the configured Menu key");
    key.scancode = SDL_SCANCODE_SPACE;
    key.key = SDLK_SPACE;
    check(mouse.shortcut(key, false) == SDLK_SPACE && mouse.shortcut(key) == SDLK_UNKNOWN,
          "Unused keyboard Jump blocked mouse-mode pause");
    unsetenv("BZ_KEYBOARD");
}

void pause_and_recovery() {
    check(!setenv("BZ_KEYBOARD", "CONTROL,SHIFT,ALT,LEFT,RIGHT,UP,DOWN,CONTROL", 1),
          "Cannot set default pause and recovery fixture");
    SDL_KeyboardEvent back{}, recover{};
    back.scancode = SDL_SCANCODE_BACKSPACE;
    back.key = SDLK_BACKSPACE;
    recover.scancode = SDL_SCANCODE_F3;
    recover.key = SDLK_F3;
    const boarder::RideKeyboard stock;
    for (bool riding_keys : {false, true})
        check(stock.shortcut(back, riding_keys) == SDLK_BACKSPACE &&
              stock.shortcut(recover, riding_keys) == SDLK_F3,
              "Unbound pause and recovery did not reach the ride as distinct commands");

    Keys keys;
    check(keys.assign(Keys::menu, Qt::Key_Backspace, false), "Cannot bind Backspace to Menu");
    const boarder::RideKeyboard menu_back;
    for (bool riding_keys : {false, true})
        check(menu_back.shortcut(back, riding_keys) == SDLK_ESCAPE &&
              menu_back.shortcut(recover, riding_keys) == SDLK_F3,
              "Binding Backspace to Menu displaced direct recovery");

    check(keys.assign(Keys::jump, Qt::Key_Backspace, false) &&
          keys.assign(Keys::menu, Qt::Key_F3, false), "Cannot bind Backspace and F3");
    const boarder::RideKeyboard menu_f3;
    check(menu_f3.shortcut(back) == SDLK_UNKNOWN && menu_f3.shortcut(back, false) == SDLK_BACKSPACE &&
          menu_f3.shortcut(recover) == SDLK_ESCAPE && menu_f3.shortcut(recover, false) == SDLK_ESCAPE,
          "Jump or Menu lost precedence over a ride shortcut");
    check(keys.assign(Keys::cant, Qt::Key_F3, false), "Cannot share F3 with Menu");
    boarder::RideKeyboard shared;
    check(shared.shortcut(recover) == SDLK_UNKNOWN && shared.shortcut(recover, false) == SDLK_ESCAPE &&
          press(shared, back.scancode).jump && press(shared, recover.scancode).cant,
          "F3 shared with Menu did not give riding controls priority");

    // A layout can change the symbol sent for a bound physical key.
    back.key = SDLK_F3;
    recover.key = SDLK_BACKSPACE;
    check(shared.shortcut(back) == SDLK_UNKNOWN && shared.shortcut(recover) == SDLK_UNKNOWN &&
          shared.shortcut(recover, false) == SDLK_ESCAPE && shared.shortcut(back, false) == SDLK_F3,
          "A different layout bypassed the bound scancode");
    back.key = SDLK_ESCAPE;
    check(shared.shortcut(back) == SDLK_ESCAPE, "A binding intercepted fixed Escape");
    unsetenv("BZ_KEYBOARD");
}

void function_keys() {
    check(!setenv("BZ_KEYBOARD", "CONTROL,SHIFT,ALT,LEFT,RIGHT,UP,DOWN,F5", 1),
          "Cannot set shortcut fixture");
    SDL_KeyboardEvent event{};
    event.scancode = SDL_SCANCODE_F5;
    event.key = SDLK_F5;
    event.down = true;
    check(boarder::RideKeyboard{}.shortcut(event) == SDLK_ESCAPE, "Restart stole the assigned Menu key");
    check(!setenv("BZ_KEYBOARD", "CONTROL,SHIFT,ALT,LEFT,RIGHT,UP,DOWN,CONTROL", 1),
          "Cannot restore unbound F5");
    check(boarder::RideKeyboard{}.shortcut(event) == SDLK_R, "Unbound F5 did not restart");
    check(!setenv("BZ_KEYBOARD", "F5,F5,F9,LEFT,RIGHT,UP,DOWN,CONTROL", 1),
          "Cannot set function key bindings");
    boarder::RideKeyboard keyboard;
    check(keyboard.shortcut(event) == SDLK_UNKNOWN, "Restart stole a bound F5");
    keyboard.enqueue(event);
    event.scancode = SDL_SCANCODE_F9;
    event.key = SDLK_F9;
    check(keyboard.shortcut(event) == SDLK_UNKNOWN, "Shortcut stole a bound F9");
    keyboard.enqueue(event);
    const auto sample = keyboard.actions(0);
    check(sample.jump && sample.cant && sample.trick, "Shared function key did not drive all bound controls");
    unsetenv("BZ_KEYBOARD");
}

void physical_restart() {
    check(!setenv("BZ_KEYBOARD", "CONTROL,SHIFT,ALT,LEFT,RIGHT,UP,DOWN,CONTROL", 1) &&
          !setenv("BZ_KEYBOARD_TIMING", "Original", 1), "Cannot select original restart timing");
    const boarder::RideKeyboard stock;
    SDL_KeyboardEvent event{};
    event.scancode = SDL_SCANCODE_F5;
    event.key = SDLK_F5;
    event.down = true;
    check(stock.shortcut(event) == SDLK_R, "Original timing changed unbound F5 shortcut routing");
    std::array<bool, SDL_SCANCODE_COUNT> held{};
    held[SDL_SCANCODE_R] = true;
    check(!stock.physical_restart(held.data()), "R alone restarted an original-timing ride");
    held[SDL_SCANCODE_F5] = true;
    check(stock.physical_restart(held.data()), "R masked a held F5");
    held[SDL_SCANCODE_R] = false;
    held[SDL_SCANCODE_LCTRL] = true;
    check(stock.physical_restart(held.data()), "Control masked a held F5");
    held[SDL_SCANCODE_LCTRL] = false;
    held[SDL_SCANCODE_F5] = false;
    check(!stock.physical_restart(held.data()), "Restart persisted after releasing F5");
    held[SDL_SCANCODE_F5] = true;
    check(stock.physical_restart(held.data()) && stock.physical_restart(held.data()),
          "F5 did not restart on every poll after pressing it again");

    check(!setenv("BZ_KEYBOARD", "CONTROL,SHIFT,ALT,F5,RIGHT,UP,DOWN,CONTROL", 1),
          "Cannot bind F5 to steering");
    const boarder::RideKeyboard steering;
    check(!steering.physical_restart(held.data()) && steering.physical_restart(held.data(), false),
          "F5 steering must take priority only when riding keys are active");
    check(!setenv("BZ_KEYBOARD", "CONTROL,SHIFT,ALT,LEFT,RIGHT,UP,DOWN,F5", 1),
          "Cannot bind F5 to Menu");
    const boarder::RideKeyboard menu;
    check(!menu.physical_restart(held.data()) && !menu.physical_restart(held.data(), false),
          "Physical restart stole Menu in keyboard or mouse mode");

    check(!unsetenv("BZ_KEYBOARD_TIMING") &&
          !setenv("BZ_KEYBOARD", "CONTROL,SHIFT,ALT,LEFT,RIGHT,UP,DOWN,CONTROL", 1),
          "Cannot restore native restart timing");
    const boarder::RideKeyboard native;
    check(!native.physical_restart(held.data()) && !native.physical_restart(held.data(), false),
          "Native timing polled F5 in addition to routing its shortcut");
    unsetenv("BZ_KEYBOARD");
}

void malformed_preferences() {
    QSettings settings("boarderzone-native", "viewer");
    for (const auto* table : {"A,B,C,D,E,F,G", "A,B,C,D,E,F,G,H,I", "A,B,C,,E,F,G,H", "A,B,C,D,E,F,G,INVALID",
                              "A,B,C,D,E,F,G,KC_ESCAPE", "A,B,C,D,E,F,G,KC_r_ALT"}) {
        settings.setValue("controls/keyboard", QString::fromLatin1(table));
        settings.sync();
        check(settings.status() == QSettings::NoError, "Cannot write malformed keyboard fixture");
        expect_defaults(Keys{});
    }
    check(Keys{}.assign(Keys::menu, Qt::Key_M, false), "Cannot repair invalid saved bindings");
    const Keys repaired;
    check(repaired[Keys::jump].code == SDLK_LCTRL && repaired[Keys::menu].code == SDLK_M,
          "Repair carried over a partial saved table");
}
} // namespace

int main(int argc, char** argv) try {
    QCoreApplication application(argc, argv);
    if (argc == 2 && std::string_view(argv[1]) == "--read") {
        expect_saved();
        return 0;
    }
    QTemporaryDir config;
    check(config.isValid(), "Cannot create keyboard fixture");
    const auto root = config.path().toStdString();
    if (setenv("XDG_CONFIG_HOME", root.c_str(), 1) || setenv("XDG_CONFIG_DIRS", root.c_str(), 1) ||
        unsetenv("BZ_KEYBOARD") || unsetenv("BZ_KEYBOARD_TIMING"))
        throw std::runtime_error("Cannot isolate keyboard preferences");
    preferences();
    malformed_preferences();
    original_queue();
    timed_edges();
    continue_key_edges();
    keypad_aliases();
    modifier_sides();
#ifdef __linux__
    capture_modifier_sides();
#endif
    menu_shortcuts();
    pause_and_recovery();
    function_keys();
    physical_restart();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
