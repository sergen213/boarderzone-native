#include "gamepad.hpp"
#include "review_controls.hpp"
#include "ride_device.hpp"
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_timer.h>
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

void physical_key(ReviewControls& controls, SDL_Keycode key, std::uint64_t timestamp, bool down) {
    controls.physical_key({.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP,
                           .timestamp = timestamp, .key = key, .down = down});
}

void review_controls() {
    ReviewControls controls;
    const auto tap = [&](SDL_Keycode key, std::uint64_t timestamp, SDL_JoystickID pad = 0) {
        if (!pad && (key == SDLK_KP_PLUS || key == SDLK_KP_MINUS)) {
            physical_key(controls, key, timestamp, true);
            physical_key(controls, key, timestamp, false);
        } else {
            controls.enqueue({.type = SDL_EVENT_KEY_DOWN, .timestamp = timestamp, .key = key}, pad);
        }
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

    physical_key(controls, SDLK_KP_PLUS, 104, true);
    physical_key(controls, SDLK_KP_PLUS, 105, false);
    physical_key(controls, SDLK_KP_PLUS, 105, true);
    physical_key(controls, SDLK_KP_MINUS, 105, true);
    expect(104, {.faster = true}, "Keypad plus missed its first press");
    expect(105, {.slower = true}, "Keypad plus rearmed without a released poll or blocked minus");
    physical_key(controls, SDLK_KP_MINUS, 106, false);
    physical_key(controls, SDLK_KP_MINUS, 106, true);
    physical_key(controls, SDLK_KP_PLUS, 106, false);
    expect(106, {}, "Keypad minus rearmed on an unsampled release");
    tap(SDLK_KP_PLUS, 107);
    tap(SDLK_KP_PLUS, 107);
    expect(107, {.faster = true}, "A released poll did not rearm keypad plus");
    expect(108, {}, "Two batched keypad taps bypassed release polling");
    tap(SDLK_KP_MINUS, 109, 11);
    expect(109, {.slower = true}, "Held keypad minus blocked a discrete controller shortcut");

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

void physical_review_controls() {
    ReviewControls controls;
    bool keys[SDL_SCANCODE_COUNT]{};
    const auto sample = [&](Uint64 deadline, bool rider, ReviewControls::Commands want,
                            ReviewControls::ViewSteps steps, const char* why) {
        controls.sample_physical(keys);
        const auto actual = controls.poll(deadline);
        const auto view = controls.views(deadline, rider);
        check(actual.faster == want.faster && actual.slower == want.slower && actual.camera == want.camera &&
              view.nearer == steps.nearer && view.farther == steps.farther, why);
    };

    // Timed edges don't replace the physical levels sampled by the observer.
    ReviewHandoff handoff;
    for (const auto key : {SDLK_KP_MINUS, SDLK_C, SDLK_F1, SDLK_F2}) {
        handoff.stage({.type = SDL_EVENT_KEY_DOWN, .timestamp = 1, .key = key, .down = true}, key);
        handoff.stage({.type = SDL_EVENT_KEY_UP, .timestamp = 2, .key = key, .down = false}, key);
    }
    ReviewControls::PhysicalKeys live;
    keys[SDL_SCANCODE_KP_MINUS] = keys[SDL_SCANCODE_C] = keys[SDL_SCANCODE_LCTRL] = true;
    keys[SDL_SCANCODE_F1] = true;
    live.sample(keys, true);
    keys[SDL_SCANCODE_LCTRL] = false;
    controls.use_physical_keyboard(live);
    handoff.transfer(controls);
    keys[SDL_SCANCODE_KP_PLUS] = true;
    sample(3, true, {.faster = true}, {}, "Review retriggered live holds or missed a fresh keypad press");
    keys[SDL_SCANCODE_KP_MINUS] = keys[SDL_SCANCODE_C] = keys[SDL_SCANCODE_F1] = false;
    sample(4, true, {}, {}, "Release across the handoff triggered a replay command");
    physical_key(controls, SDLK_KP_PLUS, 4, false);
    physical_key(controls, SDLK_KP_PLUS, 5, true);
    keys[SDL_SCANCODE_C] = keys[SDL_SCANCODE_LCTRL] = true;
    sample(5, true, {}, {}, "An unsampled release rearmed keypad plus or Ctrl+C switched cameras");
    keys[SDL_SCANCODE_LCTRL] = false;
    sample(6, true, {}, {}, "Releasing Ctrl alone switched cameras");
    keys[SDL_SCANCODE_C] = keys[SDL_SCANCODE_KP_PLUS] = false;
    keys[SDL_SCANCODE_F1] = keys[SDL_SCANCODE_F2] = true;
    sample(7, false, {}, {}, "Spectator applied a rider step");
    sample(8, true, {}, {.nearer = true, .farther = true}, "Spectator consumed fresh rider steps");
    keys[SDL_SCANCODE_F1] = keys[SDL_SCANCODE_F2] = false;
    sample(9, false, {}, {}, "Spectator applied a rider release");
    keys[SDL_SCANCODE_F1] = keys[SDL_SCANCODE_F2] = true;
    sample(10, false, {}, {}, "Spectator applied a re-press");
    sample(11, true, {}, {}, "Spectator release and re-press rearmed consumed rider steps");

    keys[SDL_SCANCODE_KP_PLUS] = keys[SDL_SCANCODE_KP_MINUS] = keys[SDL_SCANCODE_C] = true;
    controls.enqueue({.type = SDL_EVENT_KEY_DOWN, .timestamp = 12, .key = SDLK_EQUALS});
    controls.enqueue({.type = SDL_EVENT_KEY_DOWN, .timestamp = 12, .key = SDLK_KP_MINUS}, 11);
    controls.enqueue({.type = SDL_EVENT_KEY_DOWN, .timestamp = 12, .key = SDLK_C}, 11);
    constexpr ReviewControls::Commands all{.faster = true, .slower = true, .camera = true};
    sample(12, true, all, {}, "Physical review missed simultaneous speed and camera presses");
    sample(13, true, all, {}, "Physical presses swallowed simultaneous keyboard or controller shortcuts");
    sample(14, true, {}, {}, "Review repeated held keys or consumed shortcuts twice");
    controls.clear();
    sample(15, true, {}, {}, "Manual replay restart rearmed consumed holds");

    keys[SDL_SCANCODE_KP_PLUS] = keys[SDL_SCANCODE_KP_MINUS] = keys[SDL_SCANCODE_C] = false;
    keys[SDL_SCANCODE_F1] = keys[SDL_SCANCODE_F2] = false;
    sample(16, true, {}, {}, "Released review controls produced a command");
    keys[SDL_SCANCODE_C] = keys[SDL_SCANCODE_F1] = keys[SDL_SCANCODE_KP_MINUS] = true;
    controls.resynchronize_physical(keys);
    sample(17, true, {}, {}, "Focus gain turned held review keys into presses");
    keys[SDL_SCANCODE_F2] = keys[SDL_SCANCODE_KP_PLUS] = true;
    sample(18, true, {.faster = true}, {.farther = true}, "Focus gain blocked fresh physical presses");
}

void review_handoff() {
    ReviewHandoff handoff;
    ReviewControls review;
    const auto press = [&](Uint64 time, SDL_Keycode raw, SDL_Keycode shortcut, SDL_Keymod mod = 0) {
        return handoff.stage({.type = SDL_EVENT_KEY_DOWN, .timestamp = time, .key = raw,
                              .mod = mod, .down = true}, shortcut);
    };
    const auto release = [&](Uint64 time, SDL_Keycode raw) {
        handoff.stage({.type = SDL_EVENT_KEY_UP, .timestamp = time, .key = raw}, SDLK_UNKNOWN);
    };
    const auto expect = [&](Uint64 deadline, ReviewControls::Commands commands,
                            ReviewControls::ViewSteps steps, const char* why) {
        const auto actual = review.poll(deadline);
        const auto view = review.views(deadline, true);
        check(actual.faster == commands.faster && actual.slower == commands.slower &&
              actual.camera == commands.camera && view.nearer == steps.nearer &&
              view.farther == steps.farther, why);
    };

    // One delayed event pump spans two live dispatches and several review dispatches.
    // The dispatch that switches modes (T = 20) still receives the tied press.
    press(9, SDLK_C, SDLK_F1);
    release(10, SDLK_C);
    press(18, SDLK_KP_MINUS, SDLK_KP_MINUS);
    press(20, SDLK_F1, SDLK_C);
    release(21, SDLK_F1);
    release(21, SDLK_KP_MINUS);
    press(21, SDLK_C, SDLK_UNKNOWN, SDL_KMOD_CTRL);
    release(21, SDLK_C);
    press(32, SDLK_F2, SDLK_SPACE);
    release(33, SDLK_F2);
    press(33, SDLK_KP_PLUS, SDLK_KP_PLUS);
    release(34, SDLK_KP_PLUS);
    press(35, SDLK_KP_MINUS, SDLK_KP_MINUS);
    press(41, SDLK_C, SDLK_F1);
    release(42, SDLK_C);
    press(43, SDLK_KP_PLUS, SDLK_KP_PLUS);
    release(44, SDLK_KP_PLUS);
    release(51, SDLK_KP_MINUS);
    press(61, SDLK_MINUS, SDLK_MINUS);

    int live_count = 0;
    const auto live = [&](SDL_Keycode key) {
        check(key == (live_count == 0 ? SDLK_F1 : SDLK_C), "Finish used a raw key instead of its live binding");
        ++live_count;
    };
    handoff.live(10, live);
    check(live_count == 1, "First live dispatch missed a press or took a future one");
    handoff.live(20, live);
    check(live_count == 2, "Finish lost the tied camera press or took a review command");
    handoff.transfer(review);
    expect(30, {}, {}, "Live press or Ctrl+C leaked into review");
    expect(40, {.faster = true, .slower = true}, {.farther = true},
           "Review lost raw F2, a keypad tap or a simultaneous hold");
    expect(50, {.faster = true, .camera = true}, {},
           "Review applied a live remap, lost a released keypad tap or repeated a hold");
    expect(60, {}, {}, "Review repeated a view or speed command on release");
    expect(70, {.slower = true}, {}, "Review lost a later speed shortcut");
    handoff.transfer(review);
    expect(80, {}, {}, "A later handoff replayed old commands");

    check(!press(81, SDLK_F1, SDLK_ESCAPE), "Finish deferred a remapped menu command");
    press(82, SDLK_F2, SDLK_F2);
    press(83, SDLK_KP_PLUS, SDLK_KP_PLUS);
    press(84, SDLK_C, SDLK_C);
    handoff.clear();
    handoff.live(82, live);
    check(live_count == 2, "Focus loss retained a live view step");
    press(85, SDLK_F1, SDLK_F1);
    handoff.transfer(review);
    expect(90, {}, {.nearer = true}, "Focus change retained old commands or dropped a fresh view step");
}

void review_arrows() {
    ReviewArrows arrows;
    const auto edge = [&](SDL_Scancode code, Uint64 time, bool down, bool repeat = false) {
        arrows.physical_key({.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP,
                             .timestamp = time, .scancode = code, .down = down, .repeat = repeat});
    };
    const auto expect = [&](Uint64 deadline, ReviewArrows::Held want, const char* why) {
        const auto held = arrows.poll(deadline);
        check(held.up == want.up && held.down == want.down, why);
    };

    edge(SDL_SCANCODE_UP, 21, false);
    edge(SDL_SCANCODE_UP, 10, true);
    edge(SDL_SCANCODE_W, 10, true);
    expect(9, {}, "Ride sampled a future arrow");
    expect(10, {.up = true}, "Ride missed Up at the deadline");
    // The entry dispatch polls even when there is no replay step in this batch.
    expect(20, {.up = true}, "Release just after entry erased held Up");
    expect(21, {}, "Catch-up ignored the Up release or used a ride binding");

    edge(SDL_SCANCODE_DOWN, 22, true);
    edge(SDL_SCANCODE_DOWN, 22, false);
    expect(22, {}, "A tap between polls scrolled results");
    edge(SDL_SCANCODE_DOWN, 23, true);
    edge(SDL_SCANCODE_UP, 23, true);
    expect(23, {.up = true, .down = true}, "Simultaneous arrows lost a direction");
    edge(SDL_SCANCODE_DOWN, 25, true);
    arrows.clear();
    edge(SDL_SCANCODE_UP, 24, true, true);
    expect(25, {}, "Focus loss retained queued arrows or a repeat revived a hold");

    edge(SDL_SCANCODE_DOWN, 26, true);
    expect(26, {.down = true}, "Down did not resume after focus loss");
    edge(SDL_SCANCODE_UP, 27, true);
    // The virtual-pad test has no keyboard focus; menu return starts neutral.
    arrows.synchronize();
    expect(27, {}, "Menu return kept a stale hold or a future arrow");

    constexpr auto last = std::numeric_limits<Uint64>::max();
    edge(SDL_SCANCODE_UP, last - 1, true);
    edge(SDL_SCANCODE_UP, last, false);
    expect(last - 1, {.up = true}, "Final release wrapped into an earlier poll");
    expect(last, {}, "Maximum deadline missed an inclusive release");
}

void review_view_steps() {
    ReviewControls controls;
    const auto edge = [&](SDL_Keycode key, std::uint64_t timestamp, bool down) {
        physical_key(controls, key, timestamp, down);
    };
    const auto expect = [&](std::uint64_t deadline, bool rider, ReviewControls::ViewSteps want, const char* why) {
        const auto actual = controls.views(deadline, rider);
        check(actual.nearer == want.nearer && actual.farther == want.farther, why);
    };

    edge(SDLK_F2, 12, false);
    edge(SDLK_F2, 10, true);
    edge(SDLK_F1, 10, true);
    edge(SDLK_F1, 10, false);
    expect(9, true, {}, "Review consumed a future view step");
    expect(10, false, {}, "Rail applied a rider step");
    expect(11, true, {.farther = true}, "Rail tap survived or a held F2 was lost before its release");
    expect(12, true, {}, "Releasing F2 stepped the rider camera");

    edge(SDLK_F1, 20, true);
    expect(20, true, {.nearer = true}, "F1 did not step nearer");
    expect(21, false, {}, "Held F1 stepped on rail");
    expect(22, true, {}, "Changing views rearmed a consumed F1 hold");
    edge(SDLK_F1, 23, false);
    edge(SDLK_F2, 24, true);
    edge(SDLK_F2, 25, false);
    edge(SDLK_F1, 25, true);
    edge(SDLK_F1, 25, false);
    edge(SDLK_F1, 26, true);
    edge(SDLK_F1, 27, false);
    expect(30, true, {.nearer = true, .farther = true}, "Batched rider taps blocked a simultaneous step");
    expect(31, true, {.nearer = true}, "Review collapsed two quick F1 taps");
    expect(32, true, {}, "Review repeated a released step");

    edge(SDLK_F1, 40, true);
    edge(SDLK_F2, 42, true);
    expect(40, false, {}, "Rail consumed F1 before clear");
    controls.clear();
    expect(42, true, {}, "Clear retained a held rail key or a queued view step");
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

SDL_Keycode poll_navigation(Gamepad& pad, Screen screen, Uint64 timestamp = 0) {
    SDL_Event event;
    auto result = SDLK_UNKNOWN;
    while (SDL_PollEvent(&event)) {
        if (timestamp) event.common.timestamp = timestamp;
        const auto key = pad.navigation(event, screen);
        if (key == SDLK_UNKNOWN) continue;
        check(result == SDLK_UNKNOWN, "Multiple commands from a single press");
        result = key;
    }
    return result;
}

void ride_batches(Gamepad& pad, SDL_Joystick* joystick) {
    // Drive both virtual devices through SDL, but put all events from one
    // physical update at the same scripted instant, independent of pump speed.
    const bool mapped = pad.mapped();
    const auto update = [&](Uint64 time, Sint16 x, Sint16 y, bool jump, bool cant, bool up) {
        check_sdl(SDL_SetJoystickVirtualAxis(joystick, 0, x));
        check_sdl(SDL_SetJoystickVirtualAxis(joystick, 1, y));
        check_sdl(SDL_SetJoystickVirtualButton(joystick, 0, jump));
        check_sdl(SDL_SetJoystickVirtualButton(joystick, 1, cant));
        if (mapped) check_sdl(SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_DPAD_UP, up));
        SDL_UpdateJoysticks();
        poll_navigation(pad, Screen::ride, time);
    };
    update(0, 0, 0, false, false, false);
    constexpr Uint64 ms = 1'000'000;
    for (const Uint64 hz : {5, 30, 60, 144, 240}) {
        pad.set_ride_sampling(true);
        const auto start = SDL_GetTicksNS();
        Uint64 tick = 1;
        // 5 Hz delivers the entire 20-tick stall before the first deadline.
        for (Uint64 frame = 1, previous = 0; tick <= 20; ++frame) {
            const auto now = frame * 1000 * ms / hz;
            const auto change = [&](Uint64 time, Sint16 x, Sint16 y, bool jump, bool cant, bool up) {
                if (previous < time && time <= now) update(start + time, x, y, jump, cant, up);
            };
            change(20 * ms, -17321, 11000, true, false, false);
            change(40 * ms + 1, -17321, 11000, true, true, true);
            change(70 * ms, 14678, -9500, false, true, true);
            change(100 * ms, 14678, -9500, false, true, false);
            change(121 * ms, 0, 0, true, false, false);
            change(129 * ms, 0, 0, false, false, false);
            previous = now;
            pad.set_ride_sampling(true);
            for (; tick <= 20 && tick * 10 * ms <= now; ++tick) {
                StickAxes axes{};
                if (tick >= 2 && tick < 7) axes = {-17321, 11000};
                if (tick >= 7 && tick <= 12) axes = {14678, -9500};
                if (mapped && tick >= 5 && tick < 10) axes.y = SDL_JOYSTICK_AXIS_MIN;
                const RideActions expected{.cant = tick >= 5 && tick <= 12, .jump = tick >= 2 && tick < 7,
                                           .stick = axes};
                check(pad.actions_at(start + tick * 10 * ms) == expected,
                      mapped ? "Mapped input changed across ride deadlines" : "Raw input changed across ride deadlines");
            }
        }
        pad.set_ride_sampling(false);
    }
}

SDL_VirtualJoystickDesc south_west_desc() {
    auto stick = virtual_pad_desc();
    stick.product_id = 0xb032;
    stick.naxes = 2;
    stick.nbuttons = 2;
    stick.button_mask = (1u << SDL_GAMEPAD_BUTTON_SOUTH) | (1u << SDL_GAMEPAD_BUTTON_WEST);
    return stick;
}

void mapped_device_selection() {
    auto incomplete = virtual_pad_desc();
    incomplete.product_id = 0xb030;
    incomplete.nbuttons = 1;
    incomplete.button_mask = 1u << SDL_GAMEPAD_BUTTON_SOUTH;
    const auto partial = SDL_AttachVirtualJoystick(&incomplete);
    check_sdl(partial != 0);
    check(SDL_IsGamepad(partial), "Incomplete device fixture did not have a mapping");
    Gamepad pad;
    check(!pad.connected() && !pad.actions(), "A mapped device missing Cant blocked keyboard fallback");

    const auto stick = south_west_desc();
    const auto stick_id = SDL_AttachVirtualJoystick(&stick);
    check_sdl(stick_id != 0);
    check(SDL_IsGamepad(stick_id), "The South/West stick did not have an SDL mapping");
    auto* raw = SDL_OpenJoystick(stick_id);
    check_sdl(raw != nullptr);
    poll_navigation(pad, Screen::ride);
    check_sdl(SDL_SetJoystickVirtualAxis(raw, 0, -17000));
    check_sdl(SDL_SetJoystickVirtualAxis(raw, 1, 23000));
    check_sdl(SDL_SetJoystickVirtualButton(raw, 0, true));
    SDL_UpdateJoysticks();
    check(poll_navigation(pad, Screen::ride) == SDLK_UNKNOWN && pad.connected() && !pad.mapped() &&
          pad.actions() == RideActions{.jump = true, .stick = StickAxes{-17000, 23000}},
          "A South/West stick did not provide raw steering and Jump");
    check_sdl(SDL_SetJoystickVirtualButton(raw, 0, false));
    check_sdl(SDL_SetJoystickVirtualButton(raw, 1, true));
    SDL_UpdateJoysticks();
    const RideActions cant{.cant = true, .stick = StickAxes{-17000, 23000}};
    check(poll_navigation(pad, Screen::ride) == SDLK_UNKNOWN && pad.actions() == cant,
          "Physical button 1 on a South/West stick must hold Cant without switching cameras");

    auto digital = virtual_pad_desc();
    digital.product_id = 0xb031;
    digital.naxes = 0;
    const auto id = SDL_AttachVirtualJoystick(&digital);
    check_sdl(id != 0);
    auto* joystick = SDL_OpenJoystick(id);
    check_sdl(joystick != nullptr);
    poll_navigation(pad, Screen::menu);
    check_sdl(SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_DPAD_RIGHT, true));
    SDL_UpdateJoysticks();
    check(poll_navigation(pad, Screen::ride) == SDLK_UNKNOWN && pad.mapped() &&
          pad.actions() == RideActions{.stick = StickAxes{SDL_JOYSTICK_AXIS_MAX, 0}},
          "A digital pad could not take over from a South/West stick");
    SDL_CloseJoystick(joystick);
    check_sdl(SDL_DetachVirtualJoystick(id));
    poll_navigation(pad, Screen::ride);
    check(pad.connected() && !pad.mapped() && pad.actions() == cant,
          "Removing the mapped pad did not restore the South/West stick's held raw controls");
    SDL_CloseJoystick(raw);
    check_sdl(SDL_DetachVirtualJoystick(stick_id));
    poll_navigation(pad, Screen::ride);
    check(!pad.connected() && !pad.actions(), "Removing the stick handed control to a one-button device");
    check_sdl(SDL_DetachVirtualJoystick(partial));
}

void queued_launch_axes(bool mapped) {
    auto desc = virtual_pad_desc();
    if (!mapped) {
        desc.type = SDL_JOYSTICK_TYPE_FLIGHT_STICK;
        desc.product_id = 0xb02f;
        desc.naxes = 2;
        desc.nbuttons = 2;
    }
    const auto id = SDL_AttachVirtualJoystick(&desc);
    check_sdl(id != 0);
    auto* joystick = SDL_OpenJoystick(id);
    check_sdl(joystick != nullptr);
    const auto move = [&](Sint16 x, Sint16 y) {
        check_sdl(SDL_SetJoystickVirtualAxis(joystick, 0, x));
        check_sdl(SDL_SetJoystickVirtualAxis(joystick, 1, y));
        SDL_UpdateJoysticks();
    };
    // Leave the center and deflection in the SDL queue across ownership.
    move(22000, 21000);
    move(0, 0);
    move(-15900, -23110);
    Gamepad pad;
    pad.set_raw_navigation(true);
    check(pad.connected() && pad.mapped() == mapped, "Wrong startup controller");
    const auto expect = [&](StickAxes axes, const char* why) {
        check(poll_navigation(pad, Screen::ride) == SDLK_UNKNOWN, "Startup motion became a command");
        pad.set_ride_sampling(true);
        const RideActions expected{.stick = axes};
        check(pad.actions() == expected && pad.actions_at(SDL_GetTicksNS()) == expected, why);
    };
    expect({}, "Queued neutral unmasked a stick held at launch");
    move(0, -20000);
    expect({}, "Releasing X also unlocked Y");
    move(17000, 0);
    expect({17000, 0}, "A fresh X deflection was blocked after center");
    move(19000, -21000);
    expect({19000, -21000}, "Y did not rearm after a genuine release");
    SDL_CloseJoystick(joystick);
    check_sdl(SDL_DetachVirtualJoystick(id));
    poll_navigation(pad, Screen::ride);
}

void menu_to_ride() {
    const auto desc = virtual_pad_desc();
    const auto id = SDL_AttachVirtualJoystick(&desc);
    check_sdl(id != 0);
    auto* joystick = SDL_OpenJoystick(id);
    check_sdl(joystick != nullptr);
    Gamepad menu;
    poll_navigation(menu, Screen::menu);
    const auto move = [&](Gamepad& pad, Screen screen, SDL_GamepadAxis axis, int value) {
        check_sdl(SDL_SetJoystickVirtualAxis(joystick, axis, static_cast<Sint16>(value)));
        SDL_UpdateJoysticks();
        return poll_navigation(pad, screen);
    };
    const RideActions centered{.stick = StickAxes{0, 0}};
    for (const int sign : {-1, 1}) {
        check(move(menu, Screen::menu, SDL_GAMEPAD_AXIS_LEFTX, sign * 24000) ==
                  (sign < 0 ? SDLK_LEFT : SDLK_RIGHT), "Stick did not navigate before launch");
        check(move(menu, Screen::menu, SDL_GAMEPAD_AXIS_LEFTX, sign * 13107) == SDLK_UNKNOWN,
              "Easing to 40 percent repeated a menu command");
        move(menu, Screen::menu, SDL_GAMEPAD_AXIS_LEFTY, -sign * 6554);
        check_sdl(SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_SOUTH, true));
        SDL_UpdateJoysticks();
        check(poll_navigation(menu, Screen::menu) == SDLK_RETURN, "Pad did not launch the ride");

        Gamepad ride;
        ride.set_ride_sampling(true);
        AutomaticRideInput automatic;
        check(ride.actions_at(SDL_GetTicksNS()) == centered && ride.actions() == centered &&
                  automatic.sample({}, ride.actions(), ride.id()) == RideActions{},
              "A partially released menu step took over Auto at launch");
        check_sdl(SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_SOUTH, false));
        SDL_UpdateJoysticks();
        poll_navigation(ride, Screen::ride);
        for (const int magnitude : {8192, 8191, 6554}) {
            move(ride, Screen::ride, SDL_GAMEPAD_AXIS_LEFTX, sign * magnitude);
            check(ride.actions_at(SDL_GetTicksNS()) == centered && ride.actions() == centered &&
                      automatic.sample({}, ride.actions(), ride.id()) == RideActions{},
                  "Releasing a menu step through the Auto threshold moved the rider");
        }
        move(ride, Screen::ride, SDL_GAMEPAD_AXIS_LEFTX, sign * 6553);
        check(ride.actions() == RideActions{.stick = StickAxes{static_cast<Sint16>(sign * 6553), 0}} &&
                  automatic.sample({}, ride.actions(), ride.id()) == RideActions{},
              "Centering one axis lost joystick precision or released the other axis");
        move(ride, Screen::ride, SDL_GAMEPAD_AXIS_LEFTX, sign * 6554);
        check(ride.actions_at(SDL_GetTicksNS()) == ride.actions() &&
                  automatic.sample({}, ride.actions(), ride.id()) == RideActions{.stick = StickAxes{static_cast<Sint16>(sign * 6554), 0}},
              "Intentional steering after centering could not activate Auto");
        move(ride, Screen::ride, SDL_GAMEPAD_AXIS_LEFTX, 0);
        move(ride, Screen::ride, SDL_GAMEPAD_AXIS_LEFTY, 0);
        menu.resynchronize();
    }
    ride_batches(menu, joystick);
    SDL_CloseJoystick(joystick);
    check_sdl(SDL_DetachVirtualJoystick(id));
    poll_navigation(menu, Screen::menu);
}

void virtual_pad() {
    const auto desc = virtual_pad_desc();
    const auto id = SDL_AttachVirtualJoystick(&desc);
    check_sdl(id != 0);
    auto* joystick = SDL_OpenJoystick(id);
    check_sdl(joystick != nullptr);
    check_sdl(SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_SOUTH, true));
    check_sdl(SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFTY, -24000));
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
    check(poll(Screen::ride) == SDLK_UNKNOWN && pad.actions() == centered,
          "Holding the menu stick and confirmation during launch steered or charged a jump");
    stick(SDL_GAMEPAD_AXIS_LEFTY, -12000, Screen::ride);
    check(pad.actions() == centered, "Releasing the launch stick partway started the rider moving");
    stick(SDL_GAMEPAD_AXIS_LEFTY, 0, Screen::ride);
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

    // A deflection too small to navigate can still be large enough to acquire Auto.
    pad.set_ride_sampling(true);
    AutomaticRideInput automatic;
    const auto expect_resume = [&](StickAxes axes, const char* why) {
        const RideActions expected{.stick = axes};
        check(pad.actions() == expected && pad.actions_at(SDL_GetTicksNS()) == expected, why);
    };
    check(button(SDL_GAMEPAD_BUTTON_START, true, Screen::ride) == SDLK_ESCAPE, "Start did not open pause");
    button(SDL_GAMEPAD_BUTTON_START, false, Screen::menu);
    check(stick(SDL_GAMEPAD_AXIS_LEFTY, -12000, Screen::menu) == SDLK_UNKNOWN,
          "A small menu deflection moved focus");
    check(button(SDL_GAMEPAD_BUTTON_SOUTH, true, Screen::menu) == SDLK_RETURN, "Resume confirmation lost");
    expect_resume({0, 0}, "A small menu deflection moved the rider on Resume");
    check(automatic.sample({}, pad.actions(), pad.id()) == RideActions{}, "Resume took over Auto");
    button(SDL_GAMEPAD_BUTTON_SOUTH, false, Screen::ride);
    stick(SDL_GAMEPAD_AXIS_LEFTY, -6554, Screen::ride);
    expect_resume({0, 0}, "The ride threshold counted as a centered stick");
    stick(SDL_GAMEPAD_AXIS_LEFTY, -9000, Screen::ride);
    expect_resume({0, 0}, "A menu axis rearmed without centering");
    stick(SDL_GAMEPAD_AXIS_LEFTY, -6553, Screen::ride);
    expect_resume({0, -6553}, "Centering did not restore the suppressed axis");
    stick(SDL_GAMEPAD_AXIS_LEFTY, -9000, Screen::ride);
    expect_resume({0, -9000}, "A fresh ride deflection stayed suppressed");
    check(automatic.sample({}, pad.actions(), pad.id()) == pad.actions(), "Centering failed to rearm Auto");

    check(button(SDL_GAMEPAD_BUTTON_START, true, Screen::ride) == SDLK_ESCAPE, "Start did not reopen pause");
    button(SDL_GAMEPAD_BUTTON_START, false, Screen::menu);
    check(stick(SDL_GAMEPAD_AXIS_LEFTY, -10000, Screen::menu) == SDLK_UNKNOWN &&
              stick(SDL_GAMEPAD_AXIS_LEFTX, 6554, Screen::menu) == SDLK_UNKNOWN,
          "Sub-navigation stick motion moved focus");
    check(button(SDL_GAMEPAD_BUTTON_SOUTH, true, Screen::menu) == SDLK_RETURN, "Second Resume confirmation lost");
    expect_resume({0, -10000}, "Resume leaked steering or suppressed an independently held ride axis");
    button(SDL_GAMEPAD_BUTTON_SOUTH, false, Screen::ride);
    stick(SDL_GAMEPAD_AXIS_LEFTX, 0, Screen::ride);
    stick(SDL_GAMEPAD_AXIS_LEFTY, 0, Screen::ride);
    pad.set_ride_sampling(false);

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
    pad.set_ride_sampling(true);
    check(pad.actions_at(SDL_GetTicksNS(), false) == centered, "Window focus guard leaked sampled input");

    SDL_Event focus{};
    focus.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    focus.common.timestamp = SDL_GetTicksNS();
    pad.navigation(focus, Screen::ride);
    check(pad.actions() == centered, "Unfocused pad did not retain neutral joystick input");
    button(SDL_GAMEPAD_BUTTON_EAST, false, Screen::ride);
    button(SDL_GAMEPAD_BUTTON_DPAD_UP, false, Screen::ride);
    check_sdl(SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFTY, 23456));
    button(SDL_GAMEPAD_BUTTON_SOUTH, true, Screen::ride);
    check(pad.actions() == centered && pad.actions_at(SDL_GetTicksNS()) == centered,
          "Changes while unfocused reached the rider");
    focus.type = SDL_EVENT_WINDOW_FOCUS_GAINED;
    focus.common.timestamp = SDL_GetTicksNS() + 1;
    pad.navigation(focus, Screen::ride);
    check(pad.actions() == RideActions{.jump = true, .stick = StickAxes{-12345, 23456}} &&
              pad.actions_at(focus.common.timestamp - 1) == centered &&
              pad.actions_at(focus.common.timestamp) == pad.actions(),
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
    check(!pad.actions() && !pad.actions_at(SDL_GetTicksNS()),
          "Disconnect left stale input before its event was delivered");
    // Simulate a borrowed SDL pump consuming the removal and the replacement's input.
    SDL_Event event;
    while (SDL_PollEvent(&event)) {}
    pad.resynchronize();
    check(pad.actions_at(SDL_GetTicksNS()) == centered, "Replacement inherited sampled input or leaked a held control");
    pad.set_ride_sampling(false);
    joystick = spare;
    check(pad.actions() == centered, "The spare's held stick or button leaked into the ride");
    check(stick(SDL_GAMEPAD_AXIS_LEFTX, 24000, Screen::menu) == SDLK_UNKNOWN,
          "Resynchronizing turned an already held stick into a menu step");
    stick(SDL_GAMEPAD_AXIS_LEFTX, 0, Screen::ride);
    stick(SDL_GAMEPAD_AXIS_LEFTX, partly_held_axis, Screen::ride);
    check(pad.actions() == RideActions{.stick = StickAxes{partly_held_axis, 0}},
          "The spare's fresh steering was suppressed or released its held button");

    button(SDL_GAMEPAD_BUTTON_EAST, false, Screen::ride);
    button(SDL_GAMEPAD_BUTTON_EAST, true, Screen::ride);
    check(pad.actions() == RideActions{.cant = true, .stick = StickAxes{partly_held_axis, 0}},
          "The replacement's held button did not rearm on release");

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
    press(Screen::menu, SDL_GAMEPAD_BUTTON_NORTH, SDLK_BACKSPACE, "Menu Y lost Backspace");
    press(Screen::ride, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, SDLK_SPACE, "Ride left shoulder no longer paused the ride");
    press(Screen::ride, SDL_GAMEPAD_BUTTON_WEST, SDLK_C, "Ride X did not cycle cameras");
    press(Screen::ride, SDL_GAMEPAD_BUTTON_NORTH, SDLK_F3, "Ride Y did not request track recovery");
    press(Screen::finish, SDL_GAMEPAD_BUTTON_NORTH, SDLK_BACKSPACE, "Finish Y lost Backspace");
    press(Screen::finish, SDL_GAMEPAD_BUTTON_SOUTH, SDLK_RETURN, "Finish A did not start results replay");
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

void raw_navigation() {
    auto desc = virtual_pad_desc();
    desc.type = SDL_JOYSTICK_TYPE_FLIGHT_STICK;
    desc.product_id = 0xb02f;
    desc.naxes = 2;
    desc.nbuttons = 2;
    desc.nhats = 2;
    const auto id = SDL_AttachVirtualJoystick(&desc);
    check_sdl(id != 0);
    auto* raw = SDL_OpenJoystick(id);
    check_sdl(raw != nullptr);
    Gamepad menu;
    poll_navigation(menu, Screen::menu);
    check_sdl(SDL_SetJoystickVirtualAxis(raw, 0, -24000));
    check_sdl(SDL_SetJoystickVirtualButton(raw, 0, true));
    check_sdl(SDL_SetJoystickVirtualButton(raw, 1, true));
    check_sdl(SDL_SetJoystickVirtualHat(raw, 0, SDL_HAT_UP));
    SDL_UpdateJoysticks();
    check(poll_navigation(menu, Screen::menu) == SDLK_UNKNOWN &&
              menu.actions() == RideActions{.cant = true, .jump = true, .stick = StickAxes{-24000, 0}},
          "An unselected joystick navigated or masked ordinary ride controls");

    menu.set_raw_navigation(true);
    const RideActions centered{.stick = StickAxes{0, 0}};
    check(menu.actions() == centered, "Opting in passed previously held controls to the rider");
    // Launch creates a separate event owner while the menu still has the device open.
    Gamepad pad;
    pad.set_raw_navigation(true);
    pad.set_ride_sampling(true);
    const auto poll = [&](Screen screen) {
        SDL_UpdateJoysticks();
        return poll_navigation(pad, screen);
    };
    const auto axis = [&](int index, Sint16 value, Screen screen = Screen::menu) {
        check_sdl(SDL_SetJoystickVirtualAxis(raw, index, value));
        return poll(screen);
    };
    const auto button = [&](int index, bool down, Screen screen) {
        check_sdl(SDL_SetJoystickVirtualButton(raw, index, down));
        return poll(screen);
    };
    const auto hat = [&](Uint8 value) {
        check_sdl(SDL_SetJoystickVirtualHat(raw, 0, value));
        return poll(Screen::menu);
    };
    const auto expect_ride = [&](RideActions expected, const char* why) {
        check(pad.actions() == expected && pad.actions_at(SDL_GetTicksNS()) == expected, why);
    };
    check(poll(Screen::ride) == SDLK_UNKNOWN && axis(0, -21000) == SDLK_UNKNOWN,
          "A joystick held at launch generated a fresh command");
    button(0, false, Screen::ride);
    axis(0, -6554, Screen::ride);
    expect_ride(centered, "Partial release at launch unmasked a held axis or Cant");
    button(0, true, Screen::ride);
    expect_ride({.jump = true, .stick = StickAxes{}}, "Jump did not rearm independently at launch");
    button(0, false, Screen::ride);
    button(1, false, Screen::ride);
    axis(0, 0, Screen::ride);

    check_sdl(SDL_SetJoystickVirtualHat(raw, 1, SDL_HAT_LEFT));
    check(poll(Screen::menu) == SDLK_UNKNOWN && hat(SDL_HAT_CENTERED) == SDLK_UNKNOWN &&
              hat(SDL_HAT_RIGHTUP) == SDLK_UNKNOWN && hat(SDL_HAT_RIGHT) == SDLK_UNKNOWN,
          "A second hat, diagonal or still-held constituent navigated");
    check(hat(SDL_HAT_LEFT) == SDLK_LEFT && hat(SDL_HAT_UP) == SDLK_UP &&
              hat(SDL_HAT_RIGHT) == SDLK_RIGHT && hat(SDL_HAT_DOWN) == SDLK_DOWN,
          "Fresh hat cardinals did not move in the requested directions");
    check(axis(1, 20000) == SDLK_UNKNOWN && hat(SDL_HAT_CENTERED) == SDLK_UNKNOWN &&
              hat(SDL_HAT_DOWN) == SDLK_UNKNOWN, "Mirrored hat and axis sent duplicate steps");
    hat(SDL_HAT_CENTERED);
    axis(1, 0);
    check(axis(0, -16384) == SDLK_UNKNOWN && axis(0, -16385) == SDLK_LEFT &&
              axis(0, -8192) == SDLK_UNKNOWN && axis(0, -23000) == SDLK_UNKNOWN &&
              axis(0, -8191) == SDLK_UNKNOWN && axis(0, -23000) == SDLK_LEFT,
          "Raw horizontal menu press or recenter boundary changed");
    axis(0, 0);
    check(axis(0, 16384) == SDLK_UNKNOWN && axis(0, 16385) == SDLK_RIGHT &&
              axis(1, -20000) == SDLK_UP && axis(1, 0) == SDLK_UNKNOWN && axis(1, 20000) == SDLK_DOWN,
          "Raw menu axes lost a direction or triggered at the positive boundary");
    axis(0, 0);
    axis(1, 0);

    check(axis(0, -19000, Screen::ride) == SDLK_UNKNOWN && axis(1, 21000) == SDLK_DOWN &&
              button(0, true, Screen::menu) == SDLK_RETURN, "Raw Resume command lost");
    const RideActions steering{.stick = StickAxes{-19000, 0}};
    expect_ride(steering, "Resume leaked Jump or menu Y, or cancelled existing steering");
    axis(1, 12000, Screen::ride);
    expect_ride(steering, "Partly releasing a menu axis steered after Resume");
    axis(1, 0, Screen::ride);
    button(0, false, Screen::ride);
    check(button(0, true, Screen::ride) == SDLK_UNKNOWN && button(1, true, Screen::ride) == SDLK_UNKNOWN &&
              axis(1, 20000, Screen::ride) == SDLK_UNKNOWN, "Raw ride holds invoked commands");
    const RideActions riding{.cant = true, .jump = true, .stick = StickAxes{-19000, 20000}};
    expect_ride(riding, "Fresh ride inputs remained masked after Resume");
    SDL_Event focus{};
    focus.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    pad.navigation(focus, Screen::ride);
    focus.type = SDL_EVENT_WINDOW_FOCUS_GAINED;
    pad.navigation(focus, Screen::ride);
    pad.set_raw_navigation(true);
    expect_ride(riding, "Refocus or unchanged selection cancelled ordinary ride holds");
    auto other = desc;
    other.nbuttons = 1;
    const auto unrelated = SDL_AttachVirtualJoystick(&other);
    check_sdl(unrelated != 0);
    check_sdl(SDL_SetJoystickVirtualHat(raw, 0, SDL_HAT_RIGHT));
    check(poll(Screen::ride) == SDLK_UNKNOWN, "A ride hat press navigated during hotplug");
    expect_ride(riding, "An unrelated device or hat press masked live steering");
    check_sdl(SDL_DetachVirtualJoystick(unrelated));
    check_sdl(SDL_SetJoystickVirtualHat(raw, 0, SDL_HAT_CENTERED));
    poll(Screen::ride);
    expect_ride(riding, "Removing another device cancelled ordinary ride holds");
    button(0, false, Screen::ride);
    button(1, false, Screen::ride);
    axis(0, 0, Screen::ride);
    axis(1, 0, Screen::ride);

    for (const auto screen : {Screen::menu, Screen::finish, Screen::replay, Screen::viewer, Screen::flight}) {
        const bool viewer = screen == Screen::viewer || screen == Screen::flight;
        const auto confirm = viewer ? SDLK_UNKNOWN : screen == Screen::replay ? SDLK_SPACE : SDLK_RETURN;
        check(button(0, true, screen) == confirm && button(0, false, screen) == SDLK_UNKNOWN &&
                  button(1, true, screen) == (viewer ? SDLK_UNKNOWN : SDLK_ESCAPE),
              "Raw confirm/back commands reached the wrong screen");
        if (!viewer) expect_ride(centered, "Raw Back also started edging");
        button(1, false, screen);
        if (screen == Screen::menu) continue;
        check_sdl(SDL_SetJoystickVirtualHat(raw, 0, SDL_HAT_UP));
        check(axis(0, 21000, screen) == SDLK_UNKNOWN && neutral_flight(pad.flight()),
              "Raw menu directions moved the viewer or navigated outside menus");
        check_sdl(SDL_SetJoystickVirtualHat(raw, 0, SDL_HAT_CENTERED));
        axis(0, 0, screen);
    }
    pad.set_raw_navigation(false);
    check(button(0, true, Screen::menu) == SDLK_UNKNOWN && hat(SDL_HAT_LEFT) == SDLK_UNKNOWN &&
              axis(1, 20000) == SDLK_UNKNOWN, "Disabling joystick navigation still delivered commands");
    expect_ride({.jump = true, .stick = StickAxes{0, 20000}}, "Disabling navigation still masked ride input");
    SDL_CloseJoystick(raw);
    check_sdl(SDL_DetachVirtualJoystick(id));
    poll_navigation(pad, Screen::ride);
}

void incomplete_navigation() {
    const auto desc = south_west_desc();
    const auto id = SDL_AttachVirtualJoystick(&desc);
    check_sdl(id != 0);
    auto* raw = SDL_OpenJoystick(id);
    check_sdl(raw != nullptr);
    Gamepad pad;
    pad.set_raw_navigation(true);
    poll_navigation(pad, Screen::menu);
    const auto press = [&](SDL_Joystick* device, int index, bool down) {
        check_sdl(SDL_SetJoystickVirtualButton(device, index, down));
        SDL_UpdateJoysticks();
        return poll_navigation(pad, Screen::menu);
    };
    check(press(raw, 0, true) == SDLK_RETURN && press(raw, 0, false) == SDLK_UNKNOWN &&
              press(raw, 1, true) == SDLK_ESCAPE && press(raw, 1, false) == SDLK_UNKNOWN,
          "A partial mapping duplicated South or used West instead of physical Back");
    auto mapped = virtual_pad_desc();
    const auto replacement = SDL_AttachVirtualJoystick(&mapped);
    check_sdl(replacement != 0);
    auto* joystick = SDL_OpenJoystick(replacement);
    check_sdl(joystick != nullptr);
    poll_navigation(pad, Screen::menu);
    check(pad.mapped() && press(raw, 0, true) == SDLK_UNKNOWN &&
              press(joystick, SDL_GAMEPAD_BUTTON_EAST, true) == SDLK_ESCAPE,
          "Explicit joystick selection overrode a fully mapped replacement");
    SDL_CloseJoystick(joystick);
    check_sdl(SDL_DetachVirtualJoystick(replacement));
    check(poll_navigation(pad, Screen::menu) == SDLK_UNKNOWN && pad.id() == id &&
              pad.actions() == RideActions{.stick = StickAxes{}} &&
              press(raw, 0, false) == SDLK_UNKNOWN && press(raw, 0, true) == SDLK_RETURN,
          "Returning to a partial mapping leaked a hold or lost the next fresh confirmation");
    SDL_CloseJoystick(raw);
    check_sdl(SDL_DetachVirtualJoystick(id));
    poll_navigation(pad, Screen::menu);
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

    pad.set_ride_sampling(true);
    stale.jbutton.which = raw_id;
    stale.jbutton.type = SDL_EVENT_JOYSTICK_BUTTON_UP;
    stale.jbutton.down = false;
    stale.jbutton.timestamp = std::numeric_limits<Uint64>::max();
    pad.navigation(stale, Screen::ride);
    pad.set_ride_sampling(false);
    pad.set_ride_sampling(true);
    check(pad.actions_at(stale.jbutton.timestamp) == raw_riding, "Restart retained pending edges or lost held raw input");

    const auto desc = virtual_pad_desc();
    const auto mapped_id = SDL_AttachVirtualJoystick(&desc);
    check_sdl(mapped_id != 0);
    auto* mapped = SDL_OpenJoystick(mapped_id);
    check_sdl(mapped != nullptr);
    check_sdl(SDL_SetJoystickVirtualAxis(mapped, SDL_GAMEPAD_AXIS_LEFTX, 13000));
    check_sdl(SDL_SetJoystickVirtualAxis(mapped, SDL_GAMEPAD_AXIS_LEFTY, -14000));
    check_sdl(SDL_SetJoystickVirtualButton(mapped, SDL_GAMEPAD_BUTTON_SOUTH, true));
    SDL_UpdateJoysticks();
    check(poll(Screen::menu) == SDLK_UNKNOWN && pad.mapped() && pad.actions() == centered &&
              pad.actions_at(SDL_GetTicksNS()) == centered,
          "A newly mapped pad did not take over from raw or leaked its held controls");
    {
        Gamepad cold;
        check(cold.mapped() && cold.actions() == centered, "Cold discovery chose raw or leaked the mapped input");
    }
    check_sdl(SDL_SetJoystickVirtualAxis(mapped, SDL_GAMEPAD_AXIS_LEFTX, 0));
    check_sdl(SDL_SetJoystickVirtualAxis(mapped, SDL_GAMEPAD_AXIS_LEFTY, 0));
    SDL_UpdateJoysticks();
    poll(Screen::ride);
    check_sdl(SDL_SetJoystickVirtualAxis(mapped, SDL_GAMEPAD_AXIS_LEFTX, 13000));
    check_sdl(SDL_SetJoystickVirtualAxis(mapped, SDL_GAMEPAD_AXIS_LEFTY, -14000));
    SDL_UpdateJoysticks();
    poll(Screen::ride);
    check(pad.actions() == RideActions{.stick = StickAxes{13000, -14000}},
          "Centering did not rearm both axes independently of the held Jump");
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
    check(pad.actions_at(SDL_GetTicksNS()) == raw_riding, "Sampled input did not recover held raw controls");
    stale.jbutton.which = mapped_id;
    stale.jbutton.timestamp = SDL_GetTicksNS();
    pad.navigation(stale, Screen::ride);
    check(pad.actions_at(stale.jbutton.timestamp) == raw_riding, "Removed device released the active stick's Cant");

    const auto burst = SDL_GetTicksNS();
    stale.jbutton.which = raw_id;
    for (Uint64 i = 1; i <= 600; ++i) {
        stale.jbutton.timestamp = burst + i;
        stale.jbutton.down = i % 2 == 0;
        stale.jbutton.type = stale.jbutton.down ? SDL_EVENT_JOYSTICK_BUTTON_DOWN : SDL_EVENT_JOYSTICK_BUTTON_UP;
        pad.navigation(stale, Screen::ride);
    }
    check(pad.actions_at(burst + 1) == centered && pad.actions_at(burst + 599) ==
              RideActions{.stick = StickAxes{-19200, 22000}} && pad.actions_at(burst + 600) == raw_riding,
          "History overflow exposed a future sample or lost recent raw edges");
    pad.set_ride_sampling(false);
    ride_batches(pad, raw);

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
                                    "0xffff/0xb02e,0xffff/0xb02f,0xffff/0xb030,0xffff/0xb031,0xffff/0xb032", SDL_HINT_OVERRIDE));
    check_sdl(SDL_Init(SDL_INIT_GAMEPAD));
    review_controls();
    physical_review_controls();
    review_handoff();
    review_arrows();
    review_view_steps();
    mapped_device_selection();
    queued_launch_axes(true);
    queued_launch_axes(false);
    menu_to_ride();
    virtual_pad();
    virtual_viewer_pad();
    virtual_stick();
    raw_navigation();
    incomplete_navigation();
    vibration();
    SDL_Quit();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    SDL_Quit();
    return 1;
}
