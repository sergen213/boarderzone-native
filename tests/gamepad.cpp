#include "gamepad.hpp"
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_init.h>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace boarder;
using Screen = Gamepad::Screen;

void check(bool condition, const char* why) {
    if (!condition) throw std::logic_error(why);
}

void check_sdl(bool success) {
    if (!success) throw std::runtime_error(SDL_GetError());
}

SDL_VirtualJoystickDesc virtual_pad_desc() {
    SDL_VirtualJoystickDesc desc{};
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.vendor_id = 0xffff;
    desc.product_id = 0xb02e;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    return desc;
}

void virtual_pad() {
    const auto desc = virtual_pad_desc();
    const auto id = SDL_AttachVirtualJoystick(&desc);
    check_sdl(id != 0);
    auto* joystick = SDL_OpenJoystick(id);
    check_sdl(joystick != nullptr);
    check_sdl(SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_SOUTH, true));
    SDL_UpdateJoysticks();
    Gamepad pad;
    const auto poll = [&](Screen screen) {
        SDL_Event event;
        auto result = SDLK_UNKNOWN;
        while (SDL_PollEvent(&event)) {
            const auto key = pad.navigation(event, screen);
            if (key == SDLK_UNKNOWN) continue;
            check(result == SDLK_UNKNOWN, "Multiple commands from a single press");
            result = key;
        }
        return result;
    };
    const auto button = [&](SDL_GamepadButton code, bool down, Screen screen) {
        check_sdl(SDL_SetJoystickVirtualButton(joystick, code, down));
        SDL_UpdateJoysticks();
        return poll(screen);
    };
    const RideActions centered{.stick = StickAxes{0, 0}};
    check(poll(Screen::ride) == SDLK_UNKNOWN && pad.actions() == centered, "Launch confirmation charged a jump");
    button(SDL_GAMEPAD_BUTTON_SOUTH, false, Screen::ride);
    check(button(SDL_GAMEPAD_BUTTON_DPAD_UP, true, Screen::menu) == SDLK_UP, "Menu did not move up");
    check(button(SDL_GAMEPAD_BUTTON_SOUTH, true, Screen::menu) == SDLK_RETURN, "Menu confirmation lost");
    check(pad.actions() == centered, "Held menu controls steered or jumped on Resume");
    button(SDL_GAMEPAD_BUTTON_DPAD_UP, false, Screen::ride);
    button(SDL_GAMEPAD_BUTTON_SOUTH, false, Screen::ride);
    check(button(SDL_GAMEPAD_BUTTON_EAST, true, Screen::menu) == SDLK_ESCAPE, "Menu back lost");
    check(pad.actions() == centered, "Back also started edging");
    button(SDL_GAMEPAD_BUTTON_EAST, false, Screen::ride);

    check_sdl(SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFTX, -12345));
    check(button(SDL_GAMEPAD_BUTTON_DPAD_UP, true, Screen::ride) == SDLK_UNKNOWN, "Ride direction navigated");
    check(button(SDL_GAMEPAD_BUTTON_SOUTH, true, Screen::ride) == SDLK_UNKNOWN, "Jump issued a command");
    check(button(SDL_GAMEPAD_BUTTON_EAST, true, Screen::ride) == SDLK_UNKNOWN, "Cant opened a menu");
    RideActions riding{.cant = true, .jump = true, .stick = StickAxes{-12345, -32768}};
    check(pad.actions() == riding, "Combined buttons or independent axes lost");
    button(SDL_GAMEPAD_BUTTON_SOUTH, false, Screen::ride);
    riding.jump = false;
    check(pad.actions() == riding, "Jump release disturbed edging");
    check(pad.actions(false) == centered, "Window focus guard leaked connected input");

    SDL_Event focus{};
    focus.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    pad.navigation(focus, Screen::ride);
    check(pad.actions() == centered, "Unfocused pad did not retain neutral joystick input");
    button(SDL_GAMEPAD_BUTTON_EAST, false, Screen::ride);
    button(SDL_GAMEPAD_BUTTON_DPAD_UP, false, Screen::ride);
    check_sdl(SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFTY, 23456));
    button(SDL_GAMEPAD_BUTTON_SOUTH, true, Screen::ride);
    check(pad.actions() == centered, "Changes while unfocused reached the rider");
    focus.type = SDL_EVENT_WINDOW_FOCUS_GAINED;
    pad.navigation(focus, Screen::ride);
    check(pad.actions() == RideActions{.jump = true, .stick = StickAxes{-12345, 23456}},
          "Focus gain did not read current axes and held buttons");
    check(button(SDL_GAMEPAD_BUTTON_START, true, Screen::ride) == SDLK_ESCAPE, "Start did not open menu");

    const auto replacement = SDL_AttachVirtualJoystick(&desc);
    check_sdl(replacement != 0);
    auto* spare = SDL_OpenJoystick(replacement);
    check_sdl(spare != nullptr);
    constexpr int partly_held_axis = 12000;
    check_sdl(SDL_SetJoystickVirtualButton(spare, SDL_GAMEPAD_BUTTON_EAST, true));
    check_sdl(SDL_SetJoystickVirtualAxis(spare, SDL_GAMEPAD_AXIS_LEFTX, partly_held_axis));
    SDL_UpdateJoysticks();
    check(poll(Screen::ride) == SDLK_UNKNOWN &&
          pad.actions() == RideActions{.jump = true, .stick = StickAxes{-12345, 23456}},
          "Adding a second pad displaced the active rider input");

    SDL_CloseJoystick(joystick);
    check_sdl(SDL_DetachVirtualJoystick(id));
    check(!pad.actions(), "Disconnect left stale input before its event was delivered");
    // Simulate a borrowed SDL pump consuming the removal and the replacement's input.
    SDL_Event event;
    while (SDL_PollEvent(&event)) {}
    pad.resynchronize();
    joystick = spare;
    check(pad.actions() == RideActions{.stick = StickAxes{partly_held_axis, 0}},
          "Resynchronizing did not adopt the spare's current axes or suppressed button state");

    button(SDL_GAMEPAD_BUTTON_EAST, false, Screen::ride);
    button(SDL_GAMEPAD_BUTTON_EAST, true, Screen::ride);
    check(pad.actions() == RideActions{.cant = true, .stick = StickAxes{partly_held_axis, 0}},
          "The replacement's held button did not rearm on release");
    check_sdl(SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFTX, 24000));
    SDL_UpdateJoysticks();
    check(poll(Screen::menu) == SDLK_UNKNOWN, "Resynchronizing turned an already held stick into a menu step");

    check(button(SDL_GAMEPAD_BUTTON_SOUTH, true, Screen::menu) == SDLK_RETURN, "Replacement could not confirm");
    check_sdl(SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_SOUTH, false));
    SDL_UpdateJoysticks();
    while (SDL_PollEvent(&event)) {}
    pad.resynchronize();
    check(button(SDL_GAMEPAD_BUTTON_SOUTH, true, Screen::menu) == SDLK_RETURN,
          "A release consumed by another event pump permanently suppressed the button");
    SDL_CloseJoystick(joystick);
    check_sdl(SDL_DetachVirtualJoystick(replacement));
    poll(Screen::menu);
    check(!pad.actions(), "Removing the replacement left stale ride input");
}

struct Motor {
    unsigned calls = 0;
    Uint16 low = 0, high = 0;
    static bool SDLCALL rumble(void* userdata, Uint16 low, Uint16 high) {
        auto& motor = *static_cast<Motor*>(userdata);
        ++motor.calls;
        motor.low = low;
        motor.high = high;
        return true;
    }
    SDL_JoystickID attach() {
        auto desc = virtual_pad_desc();
        desc.userdata = this;
        desc.Rumble = rumble;
        const auto id = SDL_AttachVirtualJoystick(&desc);
        check_sdl(id != 0);
        return id;
    }
};

void vibration() {
    Motor first, second;
    const auto id = first.attach();
    Gamepad pad;
    const auto poll = [&] {
        SDL_Event event;
        while (SDL_PollEvent(&event)) pad.navigation(event, Screen::ride);
    };
    const auto submit = [&](int count, float amplitude, float frequency) {
        for (int request = 0; request < count; ++request) pad.submit_vibration(amplitude, frequency);
    };
    const auto stopped = [](const Motor& motor) { return motor.low == 0 && motor.high == 0; };

    submit(11, 1.f, 25.f);
    check(first.calls == 0, "Vibrated before the twelfth request");
    submit(1, 0.5f, 25.f);
    check(first.calls == 1 && first.low == 16384 && first.high == 16384,
          "Did not submit the latest request's gain-scaled strength");
    submit(11, 1.f, 0.f);
    check(first.calls == 1, "A non-submitted zero frequency stopped the motors");
    submit(1, 1.f, 0.f);
    check(first.calls == 2 && stopped(first), "Submitted zero frequency did not stop both motors");

    submit(12, 1.f, 25.f);
    check(first.calls == 3 && !stopped(first), "Did not resume at the next submission");
    submit(12, std::numeric_limits<float>::quiet_NaN(), 25.f);
    check(first.calls == 4 && stopped(first), "Non-finite amplitude did not silence the motors");

    submit(12, 1.f, 25.f);
    submit(5, 1.f, 25.f);
    pad.clear_vibration();
    check(first.calls == 6 && stopped(first), "Clearing active vibration did not stop both motors");
    submit(11, 1.f, 25.f);
    check(first.calls == 6, "Clearing did not reset the submission phase");
    submit(1, 1.f, 25.f);

    const auto unselected = second.attach();
    submit(5, 1.f, 25.f);
    check(first.calls == 7 && second.calls == 0, "Vibration reached an unselected pad");
    check_sdl(SDL_DetachVirtualJoystick(unselected));
    check_sdl(SDL_DetachVirtualJoystick(id));
    poll();
    check(!pad.actions(), "Expected no selected pad after unplugging");
    submit(7, 1.f, 25.f);
    const auto replacement = second.attach();
    poll();
    submit(11, 2.f, 25.f);
    check(second.calls == 0, "Reconnect inherited the old pad's partial submission");
    submit(1, 2.f, 25.f);
    check(second.calls == 1 && second.low == 65535 && second.high == 65535,
          "The reconnected pad did not receive finite saturated vibration");
    submit(5, 1.f, 25.f);
    SDL_Event focus{};
    focus.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    pad.navigation(focus, Screen::ride);
    check(second.calls == 2 && stopped(second), "Focus loss did not stop the active motors");
    submit(12, 1.f, 25.f);
    check(second.calls == 2, "An unfocused pad accepted vibration");
    focus.type = SDL_EVENT_WINDOW_FOCUS_GAINED;
    pad.navigation(focus, Screen::ride);
    submit(11, 1.f, 25.f);
    check(second.calls == 2, "Focus gain inherited the interrupted submission phase");
    submit(1, 1.f, 25.f);
    check(second.calls == 3 && !stopped(second), "Focus gain did not restore vibration");
    check_sdl(SDL_DetachVirtualJoystick(replacement));
    poll();
}
} // namespace

int main() try {
    // Restrict discovery to the test descriptors' synthetic VID/PID.
    check_sdl(SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_HIDAPI, "0", SDL_HINT_OVERRIDE));
    check_sdl(SDL_SetHintWithPriority(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT, "0xffff/0xb02e", SDL_HINT_OVERRIDE));
    check_sdl(SDL_Init(SDL_INIT_GAMEPAD));
    virtual_pad();
    vibration();
    SDL_Quit();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    SDL_Quit();
    return 1;
}
