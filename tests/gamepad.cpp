#include "gamepad.hpp"
#include "review_controls.hpp"
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_init.h>
#include <cstdint>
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

void review_controls() {
    ReviewControls controls;
    const auto tap = [&](SDL_Keycode key, std::uint64_t timestamp, SDL_JoystickID pad = 0) {
        controls.enqueue({.type = SDL_EVENT_KEY_DOWN, .timestamp = timestamp, .key = key}, pad);
    };
    const auto expect = [&](std::uint64_t deadline, ReviewControls::Commands want, const char* why) {
        const auto actual = controls.poll(deadline);
        check(actual.faster == want.faster && actual.slower == want.slower && actual.camera == want.camera, why);
    };

    for (const bool faster_first : {false, true}) {
        tap(faster_first ? SDLK_PLUS : SDLK_MINUS, 10);
        tap(SDLK_C, 10);
        tap(faster_first ? SDLK_MINUS : SDLK_PLUS, 10);
        expect(9, {}, "Review applied a command before its event time");
        expect(10, {.faster = true, .slower = true, .camera = true},
               "Press order dropped a simultaneous review command");
        expect(11, {}, "A simultaneous review command repeated on the next dispatch");
    }

    // A future timestamp must not hide an already-due tap of the same action.
    tap(SDLK_KP_PLUS, 23);
    tap(SDLK_EQUALS, 21);
    tap(SDLK_KP_MINUS, 22);
    expect(21, {.faster = true}, "Review catch-up did not separate command timestamps");
    expect(22, {.slower = true}, "Review applied a future speed command during catch-up");
    expect(23, {.faster = true}, "Review dropped a future speed command");

    tap(SDLK_EQUALS, 30);
    tap(SDLK_PLUS, 30);
    tap(SDLK_KP_PLUS, 31);
    tap(SDLK_C, 31);
    expect(100, {.faster = true, .camera = true}, "A burst of faster taps blocked the camera");
    expect(101, {.faster = true}, "Review collapsed two quick faster taps");
    expect(102, {.faster = true}, "Review dropped a tap over a stalled frame");
    expect(103, {}, "Review replayed an already consumed tap");

    tap(SDLK_MINUS, 110);
    tap(SDLK_C, 111);
    controls.clear();
    tap(SDLK_PLUS, 110);
    expect(110, {.faster = true}, "Clearing at a dispatch boundary retained a stale speed command");
    expect(111, {}, "Clearing at a dispatch boundary retained a stale future camera command");

    constexpr SDL_JoystickID removed = 11, still_connected = 22;
    tap(SDLK_EQUALS, 120, removed);
    tap(SDLK_KP_PLUS, 125, still_connected);
    tap(SDLK_PLUS, 122);
    tap(SDLK_EQUALS, 126, removed);
    tap(SDLK_C, 121, removed);
    tap(SDLK_C, 124, still_connected);
    tap(SDLK_MINUS, 122);
    tap(SDLK_KP_MINUS, 123, removed);
    controls.disconnect(removed);
    expect(121, {}, "Unplug left the removed pad's due presses queued");
    expect(122, {.faster = true, .slower = true}, "Unplug lost or delayed queued keyboard presses");
    expect(123, {}, "Unplug left the removed pad's future slower press queued");
    expect(124, {.camera = true}, "Unplug lost the still-connected pad's camera press");
    expect(125, {.faster = true}, "Unplug lost the still-connected pad's faster press");
    expect(126, {}, "Unplug left the removed pad's future faster press queued");
}

bool neutral_flight(const Gamepad::Flight& motion) {
    return motion.strafe == 0 && motion.advance == 0 && motion.rise == 0 &&
           motion.look_right == 0 && motion.look_down == 0;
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

SDL_Keycode poll_navigation(Gamepad& pad, Screen screen) {
    SDL_Event event;
    auto result = SDLK_UNKNOWN;
    while (SDL_PollEvent(&event)) {
        const auto key = pad.navigation(event, screen);
        if (key == SDLK_UNKNOWN) continue;
        check(result == SDLK_UNKNOWN, "Multiple commands from a single press");
        result = key;
    }
    return result;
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
    const auto poll = [&](Screen screen) { return poll_navigation(pad, screen); };
    const auto button = [&](SDL_GamepadButton code, bool down, Screen screen) {
        check_sdl(SDL_SetJoystickVirtualButton(joystick, code, down));
        SDL_UpdateJoysticks();
        return poll(screen);
    };
    const auto stick = [&](SDL_GamepadAxis axis, Sint16 value, Screen screen) {
        check_sdl(SDL_SetJoystickVirtualAxis(joystick, axis, value));
        SDL_UpdateJoysticks();
        return poll(screen);
    };
    const RideActions centered{.stick = StickAxes{0, 0}};
    check(poll(Screen::ride) == SDLK_UNKNOWN && pad.actions() == centered, "Launch confirmation charged a jump");
    button(SDL_GAMEPAD_BUTTON_SOUTH, false, Screen::ride);
    check(button(SDL_GAMEPAD_BUTTON_RIGHT_STICK, true, Screen::viewer) == SDLK_J,
          "A recording could not switch to course cameras");
    button(SDL_GAMEPAD_BUTTON_RIGHT_STICK, false, Screen::viewer);
    check(button(SDL_GAMEPAD_BUTTON_RIGHT_STICK, true, Screen::replay) == SDLK_UNKNOWN,
          "A viewer shortcut changed the automatic results replay");
    button(SDL_GAMEPAD_BUTTON_RIGHT_STICK, false, Screen::replay);
    check(button(SDL_GAMEPAD_BUTTON_DPAD_UP, true, Screen::menu) == SDLK_UP, "Menu did not move up");
    check(button(SDL_GAMEPAD_BUTTON_SOUTH, true, Screen::menu) == SDLK_RETURN, "Menu confirmation lost");
    check(pad.actions() == centered, "Held menu controls steered or jumped on Resume");
    button(SDL_GAMEPAD_BUTTON_DPAD_UP, false, Screen::ride);
    button(SDL_GAMEPAD_BUTTON_SOUTH, false, Screen::ride);
    check(button(SDL_GAMEPAD_BUTTON_EAST, true, Screen::menu) == SDLK_ESCAPE, "Menu back lost");
    check(pad.actions() == centered, "Back also started edging");
    button(SDL_GAMEPAD_BUTTON_EAST, false, Screen::ride);

    check(stick(SDL_GAMEPAD_AXIS_LEFTX, 24000, Screen::ride) == SDLK_UNKNOWN, "Ride steering navigated");
    check(button(SDL_GAMEPAD_BUTTON_START, true, Screen::ride) == SDLK_ESCAPE, "Start did not pause the ride");
    button(SDL_GAMEPAD_BUTTON_START, false, Screen::menu);
    check(stick(SDL_GAMEPAD_AXIS_LEFTX, 26000, Screen::menu) == SDLK_UNKNOWN,
          "An axis held from the ride moved menu focus");
    check(stick(SDL_GAMEPAD_AXIS_LEFTY, -24000, Screen::menu) == SDLK_UP, "Stick did not move pause menu focus");
    check(stick(SDL_GAMEPAD_AXIS_LEFTY, -12000, Screen::menu) == SDLK_UNKNOWN, "Stick jitter moved pause menu focus");
    check(button(SDL_GAMEPAD_BUTTON_SOUTH, true, Screen::menu) == SDLK_RETURN, "Stick user could not confirm Resume");
    check(pad.actions() == RideActions{.stick = StickAxes{26000, 0}},
          "Resume leaked the menu axis or cancelled the independently held ride axis");
    button(SDL_GAMEPAD_BUTTON_SOUTH, false, Screen::ride);
    stick(SDL_GAMEPAD_AXIS_LEFTY, 4000, Screen::ride);
    check(pad.actions() == RideActions{.stick = StickAxes{26000, 4000}},
          "The menu axis stayed suppressed after returning to the dead zone");
    stick(SDL_GAMEPAD_AXIS_LEFTY, 24000, Screen::ride);
    check(pad.actions() == RideActions{.stick = StickAxes{26000, 24000}}, "Fresh rider movement did not rearm the axis");
    stick(SDL_GAMEPAD_AXIS_LEFTY, 0, Screen::ride);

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

    check_sdl(SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_START, true));
    SDL_UpdateJoysticks();
    // Hold back the real press so this also covers SDL versions that flush
    // pending input events on removal.
    SDL_Event pending_press{};
    while (SDL_PollEvent(&event)) {
        if (event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN && event.gbutton.which == replacement &&
            event.gbutton.button == SDL_GAMEPAD_BUTTON_START) {
            pending_press = event;
            break;
        }
        pad.navigation(event, Screen::menu);
    }
    check(pending_press.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN, "Virtual pad did not queue Start");
    SDL_CloseJoystick(joystick);
    check_sdl(SDL_DetachVirtualJoystick(replacement));
    check(pad.navigation(pending_press, Screen::menu) == SDLK_UNKNOWN,
          "An unplugged pad's pending Start closed the menu before removal was delivered");
    poll(Screen::menu);
    check(!pad.actions(), "Removing the replacement left stale ride input");
}

void virtual_viewer_pad() {
    constexpr auto low = SDL_JOYSTICK_AXIS_MIN, high = SDL_JOYSTICK_AXIS_MAX;
    Gamepad pad;
    check(!pad.connected() && neutral_flight(pad.flight()), "An absent pad moved the free camera");

    const auto desc = virtual_pad_desc();
    const auto id = SDL_AttachVirtualJoystick(&desc);
    check_sdl(id != 0);
    auto* joystick = SDL_OpenJoystick(id);
    check_sdl(joystick != nullptr);
    const auto poll = [&](Screen screen) { return poll_navigation(pad, screen); };
    const auto press = [&](Screen screen, SDL_GamepadButton button, SDL_Keycode key, const char* why) {
        check_sdl(SDL_SetJoystickVirtualButton(joystick, button, true));
        SDL_UpdateJoysticks();
        check(poll(screen) == key, why);
        check_sdl(SDL_SetJoystickVirtualButton(joystick, button, false));
        SDL_UpdateJoysticks();
        check(poll(screen) == SDLK_UNKNOWN, "A button release emitted a command");
    };
    const auto axis = [&](Screen screen, SDL_GamepadAxis control, Sint16 position) {
        check_sdl(SDL_SetJoystickVirtualAxis(joystick, control, position));
        SDL_UpdateJoysticks();
        return poll(screen);
    };
    check(poll(Screen::viewer) == SDLK_UNKNOWN && pad.mapped() && neutral_flight(pad.flight()),
          "An idle mapped pad moved the free camera or emitted a viewer command");

    constexpr struct {
        SDL_GamepadButton button;
        SDL_Keycode key;
        const char* why;
    } viewer_commands[] = {
        {SDL_GAMEPAD_BUTTON_DPAD_LEFT, SDLK_LEFT, "Viewer D-pad left could not seek backward"},
        {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, SDLK_RIGHT, "Viewer D-pad right could not seek forward"},
        {SDL_GAMEPAD_BUTTON_DPAD_UP, SDLK_PAGEUP, "Viewer D-pad up could not step backward"},
        {SDL_GAMEPAD_BUTTON_DPAD_DOWN, SDLK_PAGEDOWN, "Viewer D-pad down could not step forward"},
        {SDL_GAMEPAD_BUTTON_RIGHT_STICK, SDLK_J, "Right stick click could not select course cameras"},
        {SDL_GAMEPAD_BUTTON_MISC1, SDLK_F12, "Share did not request a viewer screenshot"},
        {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, SDLK_MINUS, "Left shoulder could not slow the viewer"},
        {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, SDLK_EQUALS, "Right shoulder could not speed up the viewer"},
        {SDL_GAMEPAD_BUTTON_WEST, SDLK_C, "X could not cycle the viewer camera"},
        {SDL_GAMEPAD_BUTTON_NORTH, SDLK_H, "Y could not toggle the viewer HUD"},
        {SDL_GAMEPAD_BUTTON_SOUTH, SDLK_SPACE, "A could not pause the viewer"},
        {SDL_GAMEPAD_BUTTON_EAST, SDLK_ESCAPE, "B could not leave the viewer"},
    };
    for (const auto screen : {Screen::viewer, Screen::flight}) {
        for (const auto& command : viewer_commands) press(screen, command.button, command.key, command.why);
    }

    check(axis(Screen::viewer, SDL_GAMEPAD_AXIS_LEFTX, high) == SDLK_RIGHT,
          "The left stick could not seek forward outside of flight");
    press(Screen::viewer, SDL_GAMEPAD_BUTTON_LEFT_STICK, SDLK_F, "Left stick click did not enter flight");
    check(pad.flight().strafe > 0, "Turning on flight lost the held strafe input");
    check(axis(Screen::flight, SDL_GAMEPAD_AXIS_LEFTX, low) == SDLK_UNKNOWN && pad.flight().strafe < 0,
          "Left stick reversal in flight sought the timeline or did not strafe");
    check(axis(Screen::flight, SDL_GAMEPAD_AXIS_LEFTX, 0) == SDLK_UNKNOWN,
          "Centering the flight stick sought the timeline");

    constexpr struct {
        SDL_GamepadAxis axis;
        float Gamepad::Flight::*channel;
        int sign;
    } flight_sticks[] = {
        {SDL_GAMEPAD_AXIS_LEFTX, &Gamepad::Flight::strafe, 1},
        {SDL_GAMEPAD_AXIS_LEFTY, &Gamepad::Flight::advance, -1},
        {SDL_GAMEPAD_AXIS_RIGHTX, &Gamepad::Flight::look_right, 1},
        {SDL_GAMEPAD_AXIS_RIGHTY, &Gamepad::Flight::look_down, 1},
    };
    for (const auto& stick : flight_sticks) {
        check(axis(Screen::flight, stick.axis, 64) == SDLK_UNKNOWN && neutral_flight(pad.flight()),
              "Tiny stick drift moved the free camera");
        check(axis(Screen::flight, stick.axis, 24000) == SDLK_UNKNOWN,
              "A flight stick issued a timeline command");
        const float partial = stick.sign * (pad.flight().*stick.channel);
        check(axis(Screen::flight, stick.axis, high) == SDLK_UNKNOWN, "Full stick travel issued a timeline command");
        auto motion = pad.flight();
        const float full = stick.sign * (motion.*stick.channel);
        motion.*stick.channel = 0;
        check(partial > 0 && partial < full && full <= 1 && neutral_flight(motion),
              "Flight stick travel was not signed, analog, normalized, and independent");
        check(axis(Screen::flight, stick.axis, low) == SDLK_UNKNOWN, "Opposite stick travel issued a timeline command");
        const float opposite = stick.sign * (pad.flight().*stick.channel);
        check(opposite < 0 && opposite >= -1, "Reversed flight stick travel did not reverse its channel");
        check(axis(Screen::flight, stick.axis, 0) == SDLK_UNKNOWN && neutral_flight(pad.flight()),
              "Centering a flight stick did not stop the free camera");
    }

    for (const auto trigger : {SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, SDL_GAMEPAD_AXIS_LEFT_TRIGGER}) {
        check(axis(Screen::flight, trigger, high) == SDLK_UNKNOWN, "A flight trigger issued a viewer command");
        const auto motion = pad.flight();
        const float rise = trigger == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER ? motion.rise : -motion.rise;
        check(rise > 0 && rise <= 1, "Flight triggers did not pitch the camera's altitude in opposite directions");
        // A virtual trigger uses the whole raw axis range; minimum is unpressed.
        check(axis(Screen::flight, trigger, low) == SDLK_UNKNOWN && neutral_flight(pad.flight()),
              "Releasing a trigger did not stop vertical flight");
    }

    check(axis(Screen::flight, SDL_GAMEPAD_AXIS_LEFTX, high) == SDLK_UNKNOWN, "Flight strafing sought the timeline");
    press(Screen::flight, SDL_GAMEPAD_BUTTON_LEFT_STICK, SDLK_F, "Left stick click did not leave flight");
    check(axis(Screen::viewer, SDL_GAMEPAD_AXIS_LEFTX, low) == SDLK_UNKNOWN,
          "A still-deflected flight stick sought the timeline immediately after landing");
    check(axis(Screen::viewer, SDL_GAMEPAD_AXIS_LEFTX, 0) == SDLK_UNKNOWN &&
          axis(Screen::viewer, SDL_GAMEPAD_AXIS_LEFTX, low) == SDLK_LEFT,
          "The viewer stick could not seek backward after recentering");
    check(axis(Screen::replay, SDL_GAMEPAD_AXIS_LEFTX, high) == SDLK_UNKNOWN,
          "The viewer seek stick changed the automatic results replay");
    press(Screen::replay, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, SDLK_MINUS, "Left shoulder could not slow results replay");
    press(Screen::replay, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, SDLK_EQUALS, "Right shoulder could not speed up results replay");
    press(Screen::replay, SDL_GAMEPAD_BUTTON_NORTH, SDLK_RETURN, "Y could not rewind results replay");
    press(Screen::replay, SDL_GAMEPAD_BUTTON_SOUTH, SDLK_SPACE, "A could not toggle replay results");
    press(Screen::replay, SDL_GAMEPAD_BUTTON_WEST, SDLK_C, "X could not cycle replay cameras");
    press(Screen::replay, SDL_GAMEPAD_BUTTON_EAST, SDLK_ESCAPE, "B could not open the replay menu");
    press(Screen::replay, SDL_GAMEPAD_BUTTON_LEFT_STICK, SDLK_UNKNOWN, "Results replay accepted free flight");
    press(Screen::replay, SDL_GAMEPAD_BUTTON_DPAD_UP, SDLK_UNKNOWN, "Results replay accepted viewer stepping");
    press(Screen::replay, SDL_GAMEPAD_BUTTON_MISC1, SDLK_UNKNOWN, "Results replay accepted viewer capture");

    press(Screen::menu, SDL_GAMEPAD_BUTTON_DPAD_UP, SDLK_UP, "Returning to the menu did not restore D-pad navigation");
    press(Screen::menu, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, SDLK_PAGEUP, "Menu left shoulder lost backward focus travel");
    press(Screen::menu, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, SDLK_TAB, "Menu right shoulder lost forward focus travel");
    press(Screen::menu, SDL_GAMEPAD_BUTTON_SOUTH, SDLK_RETURN, "Returning to the menu did not restore confirmation");
    press(Screen::ride, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, SDLK_SPACE, "Ride left shoulder no longer paused the ride");
    check(axis(Screen::ride, SDL_GAMEPAD_AXIS_LEFTX, low) == SDLK_UNKNOWN &&
          pad.actions() == RideActions{.stick = StickAxes{low, 0}},
          "Returning to a ride lost analog steering or sought the timeline");

    // No window is needed to exercise the focus guard around the real device state.
    SDL_Event focus{};
    focus.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    pad.navigation(focus, Screen::flight);
    check(neutral_flight(pad.flight()), "An unfocused mapped pad moved the free camera");
    focus.type = SDL_EVENT_WINDOW_FOCUS_GAINED;
    pad.navigation(focus, Screen::flight);
    check(pad.flight().strafe < 0, "Regaining focus did not restore current flight input");
    SDL_CloseJoystick(joystick);
    check_sdl(SDL_DetachVirtualJoystick(id));
    check(!pad.connected() && neutral_flight(pad.flight()), "An unplugged pad left stale flight input before removal");
    check(poll(Screen::flight) == SDLK_UNKNOWN && neutral_flight(pad.flight()),
          "Removing the mapped pad emitted a command or left stale flight input");
}

void virtual_stick() {
    const auto attach_stick = [](Uint16 axes, Uint16 buttons) {
        auto desc = virtual_pad_desc();
        desc.type = SDL_JOYSTICK_TYPE_FLIGHT_STICK;
        desc.product_id = 0xb02f;
        desc.naxes = axes;
        desc.nbuttons = buttons;
        const auto id = SDL_AttachVirtualJoystick(&desc);
        check_sdl(id != 0);
        check(!SDL_IsGamepad(id), "The raw fixture was mapped by SDL");
        return id;
    };
    const auto single_axis = attach_stick(1, 2);
    const auto single_button = attach_stick(2, 1);
    Gamepad pad;
    check(!pad.connected() && !pad.actions(), "An incomplete stick prevented keyboard fallback");

    const auto poll = [&](Screen screen) { return poll_navigation(pad, screen); };
    auto raw_id = attach_stick(2, 2);
    auto* raw = SDL_OpenJoystick(raw_id);
    check_sdl(raw != nullptr);
    const auto raw_input = [&](Sint16 x, Sint16 y, bool jump, bool cant) {
        check_sdl(SDL_SetJoystickVirtualAxis(raw, 0, x));
        check_sdl(SDL_SetJoystickVirtualAxis(raw, 1, y));
        check_sdl(SDL_SetJoystickVirtualButton(raw, 0, jump));
        check_sdl(SDL_SetJoystickVirtualButton(raw, 1, cant));
        SDL_UpdateJoysticks();
    };
    constexpr auto low = SDL_JOYSTICK_AXIS_MIN, high = SDL_JOYSTICK_AXIS_MAX;
    const RideActions centered{.stick = StickAxes{0, 0}};
    raw_input(low, high, true, true);
    check(poll(Screen::menu) == SDLK_UNKNOWN, "A raw stick navigated the menu on attachment");
    check(pad.connected() && !pad.mapped(), "A raw stick was unavailable for explicit joystick selection or counted for Auto");
    check(pad.actions() == RideActions{.cant = true, .jump = true, .stick = StickAxes{low, high}},
          "Hotplug lost a raw stick's held buttons or clipped its first axis extremes");
    check(neutral_flight(pad.flight()), "A raw ride stick moved the free camera");
    raw_input(low, high, false, true);
    check(poll(Screen::ride) == SDLK_UNKNOWN && pad.actions() == RideActions{.cant = true, .stick = StickAxes{low, high}},
          "Releasing raw Jump cancelled Cant or changed steering");
    check(pad.actions(false) == centered, "The window focus guard did not neutralize the raw stick");

    SDL_Event focus{};
    focus.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    pad.navigation(focus, Screen::ride);
    raw_input(high, low, true, false);
    check(poll(Screen::ride) == SDLK_UNKNOWN && pad.connected() && pad.actions() == centered,
          "An unfocused raw stick continued driving the rider or fell back to keyboard");
    focus.type = SDL_EVENT_WINDOW_FOCUS_GAINED;
    pad.navigation(focus, Screen::ride);
    check(pad.actions() == RideActions{.jump = true, .stick = StickAxes{high, low}},
          "Regaining focus lost the raw stick's current held button or opposite axis extremes");

    raw_input(high, low, true, true);
    SDL_Event event, stale{};
    while (SDL_PollEvent(&event)) {
        if (event.type == SDL_EVENT_JOYSTICK_BUTTON_DOWN && event.jbutton.which == raw_id &&
            event.jbutton.button == 1) {
            stale = event;
            break;
        }
        pad.navigation(event, Screen::ride);
    }
    check(stale.type == SDL_EVENT_JOYSTICK_BUTTON_DOWN, "The virtual stick did not queue Cant");
    SDL_CloseJoystick(raw);
    check_sdl(SDL_DetachVirtualJoystick(raw_id));
    check(!pad.connected() && !pad.actions(), "A detached raw stick blocked keyboard fallback before its event");
    check(pad.navigation(stale, Screen::menu) == SDLK_UNKNOWN, "A detached raw stick's pending press reached the menu");
    check(poll(Screen::ride) == SDLK_UNKNOWN && !pad.actions(), "Removal left stale raw input with only incomplete sticks");

    raw_id = attach_stick(2, 2);
    raw = SDL_OpenJoystick(raw_id);
    check_sdl(raw != nullptr);
    raw_input(-19200, 22000, false, true);
    const RideActions raw_riding{.cant = true, .stick = StickAxes{-19200, 22000}};
    check(poll(Screen::ride) == SDLK_UNKNOWN && pad.connected() && pad.actions() == raw_riding,
          "A reconnected raw stick did not recover rider control");

    const auto desc = virtual_pad_desc();
    const auto mapped_id = SDL_AttachVirtualJoystick(&desc);
    check_sdl(mapped_id != 0);
    auto* mapped = SDL_OpenJoystick(mapped_id);
    check_sdl(mapped != nullptr);
    check_sdl(SDL_SetJoystickVirtualAxis(mapped, SDL_GAMEPAD_AXIS_LEFTX, 13000));
    check_sdl(SDL_SetJoystickVirtualAxis(mapped, SDL_GAMEPAD_AXIS_LEFTY, -14000));
    check_sdl(SDL_SetJoystickVirtualButton(mapped, SDL_GAMEPAD_BUTTON_SOUTH, true));
    SDL_UpdateJoysticks();
    const RideActions analog{.stick = StickAxes{13000, -14000}};
    check(poll(Screen::menu) == SDLK_UNKNOWN && pad.mapped() && pad.actions() == analog,
          "A newly mapped pad did not take over from raw, or its held South issued an action");
    {
        Gamepad cold;
        check(cold.mapped() && cold.actions() == analog, "Cold discovery preferred the older raw stick over a mapped pad");
    }
    const auto button = [&](SDL_GamepadButton code, bool down, Screen screen) {
        check_sdl(SDL_SetJoystickVirtualButton(mapped, code, down));
        SDL_UpdateJoysticks();
        return poll(screen);
    };
    check(button(SDL_GAMEPAD_BUTTON_SOUTH, false, Screen::ride) == SDLK_UNKNOWN &&
          button(SDL_GAMEPAD_BUTTON_SOUTH, true, Screen::ride) == SDLK_UNKNOWN,
          "A fresh mapped jump issued a command after takeover");
    check(button(SDL_GAMEPAD_BUTTON_DPAD_UP, true, Screen::ride) == SDLK_UNKNOWN &&
          pad.actions() == RideActions{.jump = true, .stick = StickAxes{13000, low}},
          "Mapped D-pad steering cancelled the independent analog axis or Jump");
    check(button(SDL_GAMEPAD_BUTTON_DPAD_UP, false, Screen::ride) == SDLK_UNKNOWN &&
          pad.actions() == RideActions{.jump = true, .stick = StickAxes{13000, -14000}},
          "Releasing mapped D-pad steering did not restore the held analog axis");
    check(button(SDL_GAMEPAD_BUTTON_DPAD_LEFT, true, Screen::menu) == SDLK_LEFT &&
          pad.actions() == RideActions{.jump = true, .stick = StickAxes{13000, -14000}},
          "A mapped pad could not navigate without leaking the menu press into steering");

    SDL_CloseJoystick(mapped);
    check_sdl(SDL_DetachVirtualJoystick(mapped_id));
    while (SDL_PollEvent(&event)) {}
    pad.resynchronize();
    check(pad.connected() && !pad.mapped() && pad.actions() == raw_riding,
          "Resynchronizing after a mapped pad was removed did not recover the raw stick's held controls");

    SDL_CloseJoystick(raw);
    check_sdl(SDL_DetachVirtualJoystick(raw_id));
    check_sdl(SDL_DetachVirtualJoystick(single_axis));
    check_sdl(SDL_DetachVirtualJoystick(single_button));
    check(poll(Screen::ride) == SDLK_UNKNOWN && !pad.connected() && !pad.actions(),
          "Unplugging all devices did not restore keyboard fallback");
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
    pad.reset_feedback();
    check(second.calls == 2, "An unfocused pad accepted vibration");
    focus.type = SDL_EVENT_WINDOW_FOCUS_GAINED;
    pad.navigation(focus, Screen::ride);
    submit(11, 1.f, 25.f);
    check(second.calls == 2, "Focus gain inherited the interrupted submission phase");
    submit(1, 1.f, 25.f);
    check(second.calls == 3 && !stopped(second), "Focus gain did not restore vibration");
    submit(11, 1.f, 25.f);
    pad.reset_feedback();
    check(second.calls == 4 && second.low == 655 && second.high == 655,
          "Input reset did not immediately replace ride vibration with the gain-scaled reset pulse");
    submit(1, 0.f, 0.f);
    check(second.calls == 5 && stopped(second), "Input reset changed the phase of scheduled vibration");
    check_sdl(SDL_DetachVirtualJoystick(replacement));
    poll();
}
} // namespace

int main() try {
    // Restrict discovery to the mapped and raw virtual descriptors' synthetic VID/PIDs.
    check_sdl(SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_HIDAPI, "0", SDL_HINT_OVERRIDE));
    check_sdl(SDL_SetHintWithPriority(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT,
                                    "0xffff/0xb02e,0xffff/0xb02f", SDL_HINT_OVERRIDE));
    check_sdl(SDL_Init(SDL_INIT_GAMEPAD));
    review_controls();
    virtual_pad();
    virtual_viewer_pad();
    virtual_stick();
    vibration();
    SDL_Quit();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    SDL_Quit();
    return 1;
}
