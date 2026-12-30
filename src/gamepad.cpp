#include "gamepad.hpp"
#include "ride_device.hpp"
#include "simulation_clock.hpp"
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_timer.h>
#include <algorithm>
#include <cmath>
#include <iostream>

namespace boarder {
namespace {
constexpr int menu_axis_press = 16384;
constexpr int menu_axis_release = 8192;
constexpr int flight_trigger_dead_zone = 2048;
constexpr int vibration_interval = 12;
constexpr std::array ride_buttons{
    SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_EAST,
    SDL_GAMEPAD_BUTTON_DPAD_LEFT, SDL_GAMEPAD_BUTTON_DPAD_RIGHT,
    SDL_GAMEPAD_BUTTON_DPAD_UP, SDL_GAMEPAD_BUTTON_DPAD_DOWN};

float normalize_axis(int value, int dead_zone) {
    const int magnitude = std::abs(value);
    if (magnitude <= dead_zone) return 0.f;
    const int limit = value < 0 ? -SDL_JOYSTICK_AXIS_MIN : SDL_JOYSTICK_AXIS_MAX;
    const float normalized = static_cast<float>(magnitude - dead_zone) / static_cast<float>(limit - dead_zone);
    return value < 0 ? -normalized : normalized;
}

bool has_ride_controls(SDL_Gamepad* pad) {
    // Both hosts' 40e510 require two directions of motion and both rider
    // buttons. A mapped digital pad can supply either axis with its D-pad.
    return SDL_GamepadHasButton(pad, SDL_GAMEPAD_BUTTON_SOUTH) &&
           SDL_GamepadHasButton(pad, SDL_GAMEPAD_BUTTON_EAST) &&
           (SDL_GamepadHasAxis(pad, SDL_GAMEPAD_AXIS_LEFTX) ||
            (SDL_GamepadHasButton(pad, SDL_GAMEPAD_BUTTON_DPAD_LEFT) &&
             SDL_GamepadHasButton(pad, SDL_GAMEPAD_BUTTON_DPAD_RIGHT))) &&
           (SDL_GamepadHasAxis(pad, SDL_GAMEPAD_AXIS_LEFTY) ||
            (SDL_GamepadHasButton(pad, SDL_GAMEPAD_BUTTON_DPAD_UP) &&
             SDL_GamepadHasButton(pad, SDL_GAMEPAD_BUTTON_DPAD_DOWN)));
}

SDL_Keycode button_command(Gamepad::Screen screen, SDL_GamepadButton button) {
    using Screen = Gamepad::Screen;
    const bool viewer = screen == Screen::viewer || screen == Screen::flight;
    const bool menu = screen == Screen::menu;
    const bool replay = screen == Screen::replay;
    switch (button) {
    case SDL_GAMEPAD_BUTTON_START:
    case SDL_GAMEPAD_BUTTON_BACK: return SDLK_ESCAPE;
    case SDL_GAMEPAD_BUTTON_EAST: return screen == Screen::ride ? SDLK_UNKNOWN : SDLK_ESCAPE;
    case SDL_GAMEPAD_BUTTON_SOUTH:
        if (screen == Screen::ride) return SDLK_UNKNOWN;
        return viewer || replay ? SDLK_SPACE : SDLK_RETURN;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return menu || viewer ? SDLK_LEFT : SDLK_UNKNOWN;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return menu || viewer ? SDLK_RIGHT : SDLK_UNKNOWN;
    case SDL_GAMEPAD_BUTTON_DPAD_UP: return viewer ? SDLK_PAGEUP : menu ? SDLK_UP : SDLK_UNKNOWN;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return viewer ? SDLK_PAGEDOWN : menu ? SDLK_DOWN : SDLK_UNKNOWN;
    case SDL_GAMEPAD_BUTTON_WEST: return menu ? SDLK_SPACE : SDLK_C;
    case SDL_GAMEPAD_BUTTON_NORTH:
        if (screen == Screen::ride) return SDLK_F3;
        return viewer ? SDLK_H : replay ? SDLK_RETURN : SDLK_BACKSPACE;
    case SDL_GAMEPAD_BUTTON_LEFT_STICK: return viewer ? SDLK_F : SDLK_UNKNOWN;
    case SDL_GAMEPAD_BUTTON_RIGHT_STICK: return viewer ? SDLK_J : SDLK_UNKNOWN;
    case SDL_GAMEPAD_BUTTON_MISC1: return viewer ? SDLK_F12 : SDLK_UNKNOWN;
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return viewer || replay ? SDLK_MINUS : menu ? SDLK_PAGEUP : SDLK_SPACE;
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return viewer || replay ? SDLK_EQUALS : menu ? SDLK_TAB : SDLK_UNKNOWN;
    default: return SDLK_UNKNOWN;
    }
}
} // namespace

Gamepad::Gamepad() : initialized_(SDL_InitSubSystem(SDL_INIT_GAMEPAD)) {
    if (initialized_) refresh_devices();
    else std::cerr << "Gamepad unavailable: " << SDL_GetError() << '\n';
}

Gamepad::~Gamepad() {
    disconnect();
    if (initialized_) SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
}

bool Gamepad::connected() const {
    return raw_ ? SDL_JoystickConnected(raw_) : mapped();
}

bool Gamepad::mapped() const {
    return mapped_ && SDL_GamepadConnected(mapped_);
}

void Gamepad::stop_rumble() {
    if (rumbling_) SDL_RumbleGamepad(mapped_, 0, 0, 0);
    rumbling_ = false;
}

void Gamepad::clear_vibration() {
    vibration_requests_ = 0;
    stop_rumble();
}

void Gamepad::submit_vibration(float amplitude, float frequency) {
    // Both hosts' 40ebf0 forward the request with old count 11 and clear it.
    if (!focused_ || !mapped_ || ++vibration_requests_ < vibration_interval) return;
    vibration_requests_ = 0;
    if (SDL_GamepadConnected(mapped_)) apply_vibration(amplitude, frequency);
}

void Gamepad::reset_feedback() {
    // DI 10004cf0 sends this directly, without advancing or resetting the host
    // vibration counter. Its separate signed axis forces are not motor rumble.
    if (focused_ && mapped()) apply_vibration(0.1f, 0.1f);
}

void Gamepad::apply_vibration(float amplitude, float frequency) {
    constexpr auto duration_ms = static_cast<Uint32>((vibration_interval * SimulationClock::tick).count());
    // DI 10004970 uses zero frequency to stop and applies amplitude as
    // both periodic magnitude and gain. SDL cannot set the waveform,
    // direction or period; send its effective strength to both motors.
    Uint16 strength = 0;
    if (std::isfinite(amplitude) && std::isfinite(frequency) && frequency > 0.f) {
        const auto magnitude = std::min(std::abs(amplitude), 1.f);
        strength = static_cast<Uint16>(std::lround(magnitude * magnitude * 65535.f));
    }
    if (!strength) {
        stop_rumble();
    } else if (SDL_RumbleGamepad(mapped_, strength, strength, duration_ms)) {
        rumbling_ = true;
    }
}

void Gamepad::set_raw_navigation(bool enabled) {
    if (raw_navigation_ == enabled) return;
    raw_navigation_ = enabled;
    if (!raw_) return;
    horizontal_ = vertical_ = {};
    buttons_ = {};
    hat_ = SDL_HAT_CENTERED;
    if (enabled) sample_held_controls();
    else sampled_at_ = 0;
    reset_sampling();
}

void Gamepad::refresh_devices(bool sync_controls, std::optional<Screen> screen) {
    if (mapped_) {
        if (SDL_GamepadConnected(mapped_) && SDL_IsGamepad(id_) && has_ride_controls(mapped_)) {
            if (sync_controls) sample_held_controls();
            return;
        }
        disconnect();
    } else if (raw_ && !SDL_JoystickConnected(raw_)) {
        disconnect();
    }

    int count = 0;
    auto* devices = SDL_GetJoysticks(&count);
    for (int i = 0; i < count; ++i) {
        const auto id = devices[i];
        if (!SDL_IsGamepad(id)) continue;
        if (auto* pad = SDL_OpenGamepad(id)) {
            if (!has_ride_controls(pad)) {
                SDL_CloseGamepad(pad);
                continue;
            }
            // Only give up a working raw stick once a mapped pad opens.
            if (raw_) disconnect();
            mapped_ = pad;
            id_ = id;
            sample_held_controls();
            break;
        }
    }
    if (!mapped_ && !raw_) {
        // An incomplete mapping can still expose both physical axes and
        // buttons 1/2. Prefer a complete mapping, then try every stick raw.
        for (int i = 0; i < count; ++i) {
            const auto id = devices[i];
            auto* joystick = SDL_OpenJoystick(id);
            if (!joystick) continue;
            if (SDL_GetNumJoystickAxes(joystick) >= 2 && SDL_GetNumJoystickButtons(joystick) >= 2) {
                raw_ = joystick;
                id_ = id;
                // A live replacement restores steering and both ride holds.
                // A new menu device must release its launch controls first.
                if (raw_navigation_) sample_held_controls(screen == Screen::ride ? screen : std::nullopt);
                break;
            }
            SDL_CloseJoystick(joystick);
        }
    } else if (raw_ && raw_navigation_ && sync_controls && !screen) {
        sample_held_controls();
    }
    SDL_free(devices);
}

void Gamepad::disconnect() {
    if (mapped_) {
        clear_vibration();
        SDL_CloseGamepad(mapped_);
        mapped_ = nullptr;
    } else if (raw_) {
        SDL_CloseJoystick(raw_);
        raw_ = nullptr;
    }
    horizontal_ = vertical_ = {};
    buttons_ = {};
    hat_ = SDL_HAT_CENTERED;
    id_ = 0;
    sampled_at_ = 0;
}

void Gamepad::MenuAxis::observe(int value, std::optional<Screen> screen) {
    const int magnitude = std::abs(value);
    if (magnitude < menu_axis_release) {
        direction = 0;
        wait_seek_center = false;
    }
    if (magnitude < AutomaticRideInput::intentional_deflection) {
        ride_direction = 0;
        wait_center = false;
        return;
    }
    // Auto activates before the first menu step. Only a continuous hold
    // from the ride may pass through pause, independently on each axis.
    const int sign = value < 0 ? -1 : 1;
    if (!screen || (screen == Screen::menu && ride_direction != sign)) wait_center = true;
    if (screen == Screen::ride && !wait_center) ride_direction = sign;
    else if (ride_direction != sign) ride_direction = 0;
}

void Gamepad::sample_held_controls(std::optional<Screen> refocus) {
    sampled_at_ = SDL_GetTicksNS();
    // A held control at launch, on another pad, or after a missed event
    // is not a fresh command. Refocusing does not swallow continuous ride input.
    if (raw_ && SDL_GetNumJoystickHats(raw_) > 0) hat_ = SDL_GetJoystickHat(raw_, 0);
    const int count = raw_ ? 2 : SDL_GAMEPAD_BUTTON_COUNT;
    for (int i = 0; i < count; ++i) {
        const auto code = raw_ ? ride_buttons[i] : static_cast<SDL_GamepadButton>(i);
        auto& button = buttons_[code];
        const bool held = raw_ ? SDL_GetJoystickButton(raw_, i) : SDL_GetGamepadButton(mapped_, code);
        button = {.down = held, .suppress_ride = held && (!refocus || button.suppress_ride)};
    }
    const auto sync_axis = [this, refocus](MenuAxis& axis, SDL_GamepadAxis code) {
        const int value = raw_ ? SDL_GetJoystickAxis(raw_, code) : SDL_GetGamepadAxis(mapped_, code);
        axis.observe(value, refocus);
        if (std::abs(value) >= menu_axis_release) {
            axis.direction = value < 0 ? -1 : 1;
            axis.wait_seek_center = true;
        }
    };
    sync_axis(horizontal_, SDL_GAMEPAD_AXIS_LEFTX);
    sync_axis(vertical_, SDL_GAMEPAD_AXIS_LEFTY);
}

void Gamepad::resynchronize() {
    if (initialized_) refresh_devices(true);
    reset_sampling();
}

void Gamepad::set_ride_sampling(bool enabled) {
    if (enabled == sampling_) return;
    sampling_ = enabled;
    reset_sampling();
}

void Gamepad::reset_sampling(Uint64 time) {
    head_ = count_ = 0;
    held_since_ = time;
    held_ = sampling_ && focused_ && connected() ? ride_snapshot() : RideState{};
}

void Gamepad::consume_change() {
    const auto& change = pending_[head_];
    if (change.axis) {
        (change.code == SDL_GAMEPAD_AXIS_LEFTX ? held_.x : held_.y) = change.value;
    } else {
        held_.pressed[change.code] = change.value != 0;
    }
    held_since_ = std::max(held_since_, change.time);
    head_ = (head_ + 1) % pending_.size();
    --count_;
}

void Gamepad::enqueue(Change change) {
    // Fold only the oldest event on overflow. The resulting state isn't
    // available to earlier ticks; never repair them from SDL's live state.
    if (count_ == pending_.size()) consume_change();
    pending_[(head_ + count_) % pending_.size()] = change;
    ++count_;
}

std::optional<RideActions> Gamepad::actions_at(Uint64 deadline, bool window_focused) {
    if (!connected()) return std::nullopt;
    if (!sampling_ || !window_focused || !focused_ || deadline < held_since_)
        return RideActions{.stick = StickAxes{0, 0}};
    // Unlike key edges, a complete press and release between polls is not a tap.
    while (count_ && pending_[head_].time <= deadline) consume_change();
    return held_.actions();
}

SDL_Keycode Gamepad::navigation(const SDL_Event& event, Screen screen) {
    if (!initialized_) return SDLK_UNKNOWN;
    if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
        focused_ = false;
        clear_vibration();
        reset_sampling();
    } else if (event.type == SDL_EVENT_WINDOW_FOCUS_GAINED) {
        if (!focused_ && (mapped() || (raw_navigation_ && raw_ && connected()))) sample_held_controls(screen);
        focused_ = true;
        reset_sampling(event.common.timestamp);
    } else if ((!mapped_ && (event.type == SDL_EVENT_JOYSTICK_ADDED ||
                             event.type == SDL_EVENT_GAMEPAD_ADDED)) ||
               (event.type == SDL_EVENT_JOYSTICK_REMOVED && event.jdevice.which == id_) ||
               (event.type == SDL_EVENT_GAMEPAD_REMOVED && event.gdevice.which == id_)) {
        const auto previous = id_;
        refresh_devices(false, screen);
        if (previous != id_ || event.type == SDL_EVENT_JOYSTICK_REMOVED ||
            event.type == SDL_EVENT_GAMEPAD_REMOVED)
            reset_sampling(event.common.timestamp);
    } else if (event.type == SDL_EVENT_GAMEPAD_REMAPPED && (!mapped_ || event.gdevice.which == id_)) {
        const auto previous = id_;
        refresh_devices(true, screen);
        if (previous != id_ || event.gdevice.which == id_) reset_sampling(event.common.timestamp);
    }
    // SDL may queue an initial neutral axis immediately before its held
    // value. Both are older than the snapshot of a newly opened controller.
    // Replaying that neutral would rearm steering without a physical release.
    if (event.common.timestamp < sampled_at_) return SDLK_UNKNOWN;
    if (raw_) {
        // Incomplete mappings can also produce gamepad events. Only consume
        // the physical stream, and never treat a hat as ride steering.
        if (event.type == SDL_EVENT_JOYSTICK_AXIS_MOTION && event.jaxis.which == id_ &&
            event.jaxis.axis < 2 && connected())
            return axis_motion(screen, event.jaxis.axis, event.jaxis.value, event.jaxis.timestamp);
        if ((event.type == SDL_EVENT_JOYSTICK_BUTTON_DOWN || event.type == SDL_EVENT_JOYSTICK_BUTTON_UP) &&
            event.jbutton.which == id_ && event.jbutton.button < 2 && connected())
            return button_motion(screen, static_cast<Uint8>(ride_buttons[event.jbutton.button]),
                                 event.jbutton.down, event.jbutton.timestamp);
        if (raw_navigation_ && event.type == SDL_EVENT_JOYSTICK_HAT_MOTION &&
            event.jhat.which == id_ && event.jhat.hat == 0 && connected())
            return hat_motion(screen, event.jhat.value);
        return SDLK_UNKNOWN;
    }
    const bool flying = screen == Screen::flight;
    if (flying && !flight_screen_ && mapped()) {
        // A stick already deflected at takeoff might not send any flight motion.
        horizontal_.wait_seek_center = std::abs(SDL_GetGamepadAxis(mapped_, SDL_GAMEPAD_AXIS_LEFTX)) >= menu_axis_release;
        vertical_.wait_seek_center = std::abs(SDL_GetGamepadAxis(mapped_, SDL_GAMEPAD_AXIS_LEFTY)) >= menu_axis_release;
    }
    flight_screen_ = flying;
    // A pending input edge can precede the removal notification in the SDL queue.
    if (event.type == SDL_EVENT_GAMEPAD_AXIS_MOTION && event.gaxis.which == id_ && mapped())
        return axis_motion(screen, event.gaxis.axis, event.gaxis.value, event.gaxis.timestamp);
    if ((event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || event.type == SDL_EVENT_GAMEPAD_BUTTON_UP) &&
        event.gbutton.which == id_ && mapped())
        return button_motion(screen, event.gbutton.button, event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN,
                             event.gbutton.timestamp);
    return SDLK_UNKNOWN;
}

SDL_Keycode Gamepad::hat_motion(Screen screen, Uint8 value) {
    const bool fresh = !(hat_ & value);
    hat_ = value;
    if (!fresh || !focused_ || screen != Screen::menu) return SDLK_UNKNOWN;
    // Some sticks report the same direction on both the hat and an axis.
    switch (value) {
    case SDL_HAT_LEFT: return horizontal_.direction == -1 ? SDLK_UNKNOWN : SDLK_LEFT;
    case SDL_HAT_RIGHT: return horizontal_.direction == 1 ? SDLK_UNKNOWN : SDLK_RIGHT;
    case SDL_HAT_UP: return vertical_.direction == -1 ? SDLK_UNKNOWN : SDLK_UP;
    case SDL_HAT_DOWN: return vertical_.direction == 1 ? SDLK_UNKNOWN : SDLK_DOWN;
    default: return SDLK_UNKNOWN;
    }
}

SDL_Keycode Gamepad::axis_motion(Screen screen, Uint8 code, Sint16 value, Uint64 time) {
    const bool vertical = code == SDL_GAMEPAD_AXIS_LEFTY;
    if (!vertical && code != SDL_GAMEPAD_AXIS_LEFTX) return SDLK_UNKNOWN;
    if (raw_ && !raw_navigation_) {
        if (sampling_ && focused_) enqueue({time, value, code, true});
        return SDLK_UNKNOWN;
    }
    auto& axis = vertical ? vertical_ : horizontal_;
    axis.observe(value, screen);
    if (std::abs(value) >= menu_axis_release && (screen == Screen::flight || !focused_))
        axis.wait_seek_center = true;
    const int step = value < -menu_axis_press ? -1 : value > menu_axis_press ? 1 : 0;
    const bool changed = step && step != axis.direction;
    if (changed) axis.direction = step;
    const bool navigate = changed && focused_ &&
        (screen == Screen::menu || (mapped_ && screen == Screen::viewer && !axis.wait_seek_center));
    // Like a menu-consumed D-pad press, this axis must not also steer on Resume.
    if (navigate && screen == Screen::menu) axis.wait_center = true;
    if (sampling_ && focused_) {
        const Sint16 effective = axis.wait_center ? 0 : value;
        enqueue({time, effective, code, true});
    }
    if (!navigate) return SDLK_UNKNOWN;
    if (raw_) {
        const auto direction = vertical ? (step < 0 ? SDL_HAT_UP : SDL_HAT_DOWN)
                                        : (step < 0 ? SDL_HAT_LEFT : SDL_HAT_RIGHT);
        if (axis.wait_seek_center || (hat_ & direction)) return SDLK_UNKNOWN;
    }
    if (vertical) return step < 0 ? SDLK_UP : SDLK_DOWN;
    return step < 0 ? SDLK_LEFT : SDLK_RIGHT;
}

SDL_Keycode Gamepad::button_motion(Screen screen, Uint8 code, bool down, Uint64 time) {
    if (raw_ && !raw_navigation_) {
        if (sampling_ && focused_) enqueue({time, down, code, false});
        return SDLK_UNKNOWN;
    }
    if (code >= buttons_.size()) return SDLK_UNKNOWN;
    auto& button = buttons_[code];
    SDL_Keycode command = SDLK_UNKNOWN;
    if (!down) {
        button = {};
    } else {
        if (button.down) return SDLK_UNKNOWN;
        button.down = true;
        if (!focused_) return SDLK_UNKNOWN;
        if (mapped_ || screen == Screen::menu || screen == Screen::finish || screen == Screen::replay)
            command = button_command(screen, static_cast<SDL_GamepadButton>(code));
        // Command edges must not also jump, cant, or steer on Resume.
        if (screen != Screen::ride && command != SDLK_UNKNOWN) button.suppress_ride = true;
    }
    if (sampling_ && focused_ && std::ranges::find(ride_buttons, code) != ride_buttons.end())
        enqueue({time, button.down && !button.suppress_ride, code, false});
    return command;
}

std::optional<RideActions> Gamepad::actions(bool window_focused) const {
    if (!connected()) return std::nullopt;
    if (!window_focused || !focused_) return RideActions{.stick = StickAxes{0, 0}};
    return ride_snapshot().actions();
}

Gamepad::RideState Gamepad::ride_snapshot() const {
    RideState state;
    if (raw_) {
        if (!horizontal_.wait_center) state.x = SDL_GetJoystickAxis(raw_, 0);
        if (!vertical_.wait_center) state.y = SDL_GetJoystickAxis(raw_, 1);
        for (int i = 0; i < 2; ++i) {
            const auto code = ride_buttons[i];
            state.pressed[code] = !buttons_[code].suppress_ride && SDL_GetJoystickButton(raw_, i);
        }
    } else {
        if (!horizontal_.wait_center) state.x = SDL_GetGamepadAxis(mapped_, SDL_GAMEPAD_AXIS_LEFTX);
        if (!vertical_.wait_center) state.y = SDL_GetGamepadAxis(mapped_, SDL_GAMEPAD_AXIS_LEFTY);
        for (const auto code : ride_buttons)
            state.pressed[code] = !buttons_[code].suppress_ride && SDL_GetGamepadButton(mapped_, code);
    }
    return state;
}

RideActions Gamepad::RideState::actions() const {
    StickAxes axes{x, y};
    if (pressed[SDL_GAMEPAD_BUTTON_DPAD_LEFT]) axes.x = SDL_JOYSTICK_AXIS_MIN;
    else if (pressed[SDL_GAMEPAD_BUTTON_DPAD_RIGHT]) axes.x = SDL_JOYSTICK_AXIS_MAX;
    if (pressed[SDL_GAMEPAD_BUTTON_DPAD_UP]) axes.y = SDL_JOYSTICK_AXIS_MIN;
    else if (pressed[SDL_GAMEPAD_BUTTON_DPAD_DOWN]) axes.y = SDL_JOYSTICK_AXIS_MAX;
    return RideActions{.cant = pressed[SDL_GAMEPAD_BUTTON_EAST],
                       .jump = pressed[SDL_GAMEPAD_BUTTON_SOUTH], .stick = axes};
}

Gamepad::Flight Gamepad::flight() const {
    if (!focused_ || !mapped()) return {};
    const auto stick = [this](SDL_GamepadAxis code) {
        return normalize_axis(SDL_GetGamepadAxis(mapped_, code), menu_axis_release);
    };
    const auto trigger = [this](SDL_GamepadAxis code) {
        return normalize_axis(SDL_GetGamepadAxis(mapped_, code), flight_trigger_dead_zone);
    };
    return {.strafe = stick(SDL_GAMEPAD_AXIS_LEFTX), .advance = -stick(SDL_GAMEPAD_AXIS_LEFTY),
            .rise = trigger(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) - trigger(SDL_GAMEPAD_AXIS_LEFT_TRIGGER),
            .look_right = stick(SDL_GAMEPAD_AXIS_RIGHTX), .look_down = stick(SDL_GAMEPAD_AXIS_RIGHTY)};
}
} // namespace boarder
