#include "gamepad.hpp"
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_init.h>
#include <iostream>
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

void virtual_pad() {
    SDL_VirtualJoystickDesc desc{};
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.vendor_id = 0xffff;
    desc.product_id = 0xb02e;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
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
    check(button(SDL_GAMEPAD_BUTTON_START, true, Screen::ride) == SDLK_ESCAPE, "Start did not open menu");
    SDL_CloseJoystick(joystick);
    check_sdl(SDL_DetachVirtualJoystick(id));
    poll(Screen::menu);
    check(!pad.actions(), "Disconnect left stale ride input");
}
} // namespace

int main() try {
    check_sdl(SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_HIDAPI, "0", SDL_HINT_OVERRIDE));
    check_sdl(SDL_SetHintWithPriority(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT, "0xffff/0xb02e", SDL_HINT_OVERRIDE));
    check_sdl(SDL_Init(SDL_INIT_GAMEPAD));
    virtual_pad();
    SDL_Quit();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    SDL_Quit();
    return 1;
}
