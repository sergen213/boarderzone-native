#include "gamepad.hpp"
#include "simulation_clock.hpp"
#include <SDL3/SDL_init.h>
#include <algorithm>
#include <cmath>
#include <iostream>

namespace boarder {
namespace {
constexpr int menu_axis_release = 8192;
constexpr int flight_trigger_dead_zone = 2048;
constexpr int vibration_interval = 12;

float normalize_axis(int value, int dead_zone) {
    const int magnitude = std::abs(value);
    if (magnitude <= dead_zone) return 0.f;
    const int limit = value < 0 ? -SDL_JOYSTICK_AXIS_MIN : SDL_JOYSTICK_AXIS_MAX;
    const float normalized = static_cast<float>(magnitude - dead_zone) / static_cast<float>(limit - dead_zone);
    return value < 0 ? -normalized : normalized;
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
    case SDL_GAMEPAD_BUTTON_NORTH: return viewer ? SDLK_H : replay ? SDLK_RETURN : SDLK_BACKSPACE;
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

void Gamepad::refresh_devices(bool sync_controls) {
    if (mapped_) {
        if (SDL_GamepadConnected(mapped_) && SDL_IsGamepad(id_)) {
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
            // Only give up a working raw stick once a mapped pad opens.
            if (raw_) disconnect();
            mapped_ = pad;
            id_ = id;
            sample_held_controls();
            break;
        }
    }
    if (!mapped_ && !raw_) {
        for (int i = 0; i < count; ++i) {
            const auto id = devices[i];
            if (SDL_IsGamepad(id)) continue;
            auto* joystick = SDL_OpenJoystick(id);
            if (!joystick) continue;
            if (SDL_GetNumJoystickAxes(joystick) >= 2 && SDL_GetNumJoystickButtons(joystick) >= 2) {
                raw_ = joystick;
                id_ = id;
                break;
            }
            SDL_CloseJoystick(joystick);
        }
    }
    SDL_free(devices);
}

void Gamepad::disconnect() {
    if (mapped_) {
        clear_vibration();
        SDL_CloseGamepad(mapped_);
        mapped_ = nullptr;
        horizontal_ = vertical_ = {};
    } else if (raw_) {
        SDL_CloseJoystick(raw_);
        raw_ = nullptr;
    }
    id_ = 0;
}

void Gamepad::sample_held_controls(bool suppress_held_ride_buttons) {
    // A held control at launch, on another pad, or after a missed event
    // is not a fresh command. Refocusing does not swallow continuous ride input.
    for (int i = 0; i < SDL_GAMEPAD_BUTTON_COUNT; ++i) {
        auto& button = buttons_[i];
        const bool held = SDL_GetGamepadButton(mapped_, static_cast<SDL_GamepadButton>(i));
        button = {.down = held, .suppress_ride = held && (suppress_held_ride_buttons || button.suppress_ride)};
    }
    const auto sync_axis = [this](MenuAxis& axis, SDL_GamepadAxis code) {
        const int value = SDL_GetGamepadAxis(mapped_, code);
        if (std::abs(value) < menu_axis_release) axis = {};
        else {
            axis.direction = value < 0 ? -1 : 1;
            axis.wait_seek_center = true;
        }
    };
    sync_axis(horizontal_, SDL_GAMEPAD_AXIS_LEFTX);
    sync_axis(vertical_, SDL_GAMEPAD_AXIS_LEFTY);
}

void Gamepad::resynchronize() {
    if (initialized_) refresh_devices(true);
}

SDL_Keycode Gamepad::navigation(const SDL_Event& event, Screen screen) {
    if (!initialized_) return SDLK_UNKNOWN;
    if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
        focused_ = false;
        clear_vibration();
    } else if (event.type == SDL_EVENT_WINDOW_FOCUS_GAINED) {
        if (!focused_ && mapped()) sample_held_controls(false);
        focused_ = true;
    } else if ((!mapped_ && (event.type == SDL_EVENT_JOYSTICK_ADDED ||
                             event.type == SDL_EVENT_GAMEPAD_ADDED)) ||
               (event.type == SDL_EVENT_JOYSTICK_REMOVED && event.jdevice.which == id_) ||
               (event.type == SDL_EVENT_GAMEPAD_REMOVED && event.gdevice.which == id_)) {
        refresh_devices();
    } else if (event.type == SDL_EVENT_GAMEPAD_REMAPPED && event.gdevice.which == id_) {
        refresh_devices(true);
    }
    const bool flying = screen == Screen::flight;
    if (flying && !flight_screen_ && mapped()) {
        // A stick already deflected at takeoff might not send any flight motion.
        horizontal_.wait_seek_center = std::abs(SDL_GetGamepadAxis(mapped_, SDL_GAMEPAD_AXIS_LEFTX)) >= menu_axis_release;
        vertical_.wait_seek_center = std::abs(SDL_GetGamepadAxis(mapped_, SDL_GAMEPAD_AXIS_LEFTY)) >= menu_axis_release;
    }
    flight_screen_ = flying;
    const bool axis_motion = event.type == SDL_EVENT_GAMEPAD_AXIS_MOTION;
    if (!axis_motion && event.type != SDL_EVENT_GAMEPAD_BUTTON_DOWN && event.type != SDL_EVENT_GAMEPAD_BUTTON_UP)
        return SDLK_UNKNOWN;
    const auto source = axis_motion ? event.gaxis.which : event.gbutton.which;
    // A pending input edge can precede the removal notification in the SDL queue.
    if (source != id_ || !mapped()) return SDLK_UNKNOWN;
    if (axis_motion) {
        const bool vertical = event.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTY;
        if (!vertical && event.gaxis.axis != SDL_GAMEPAD_AXIS_LEFTX) return SDLK_UNKNOWN;
        auto& axis = vertical ? vertical_ : horizontal_;
        const int value = event.gaxis.value;
        if (std::abs(value) < menu_axis_release) axis = {};
        else if (flying || !focused_) axis.wait_seek_center = true;
        const int step = value < -16384 ? -1 : value > 16384 ? 1 : 0;
        if (!step || step == axis.direction) return SDLK_UNKNOWN;
        axis.direction = step;
        if (!focused_ || (screen != Screen::menu && (screen != Screen::viewer || axis.wait_seek_center)))
            return SDLK_UNKNOWN;
        // Like a menu-consumed D-pad press, this axis must not also steer on Resume.
        if (screen == Screen::menu) axis.wait_center = true;
        if (vertical) return step < 0 ? SDLK_UP : SDLK_DOWN;
        return step < 0 ? SDLK_LEFT : SDLK_RIGHT;
    }
    const auto code = event.gbutton.button;
    if (code >= buttons_.size()) return SDLK_UNKNOWN;
    auto& button = buttons_[code];
    if (event.type == SDL_EVENT_GAMEPAD_BUTTON_UP) {
        button = {};
        return SDLK_UNKNOWN;
    }
    if (button.down) return SDLK_UNKNOWN;
    button.down = true;
    if (!focused_) return SDLK_UNKNOWN;
    const auto command = button_command(screen, static_cast<SDL_GamepadButton>(code));
    // Command edges must not also jump, cant, or steer on Resume.
    if (screen != Screen::ride && command != SDLK_UNKNOWN) button.suppress_ride = true;
    return command;
}

std::optional<RideActions> Gamepad::actions(bool window_focused) const {
    if (!connected()) return std::nullopt;
    if (!window_focused || !focused_) return RideActions{.stick = StickAxes{0, 0}};
    if (raw_) {
        return RideActions{.cant = SDL_GetJoystickButton(raw_, 1),
                           .jump = SDL_GetJoystickButton(raw_, 0),
                           .stick = StickAxes{SDL_GetJoystickAxis(raw_, 0), SDL_GetJoystickAxis(raw_, 1)}};
    }
    StickAxes axes{};
    if (!horizontal_.wait_center) axes.x = SDL_GetGamepadAxis(mapped_, SDL_GAMEPAD_AXIS_LEFTX);
    if (!vertical_.wait_center) axes.y = SDL_GetGamepadAxis(mapped_, SDL_GAMEPAD_AXIS_LEFTY);
    const auto pressed = [this](SDL_GamepadButton button) {
        return !buttons_[button].suppress_ride && SDL_GetGamepadButton(mapped_, button);
    };
    if (pressed(SDL_GAMEPAD_BUTTON_DPAD_LEFT)) axes.x = SDL_JOYSTICK_AXIS_MIN;
    else if (pressed(SDL_GAMEPAD_BUTTON_DPAD_RIGHT)) axes.x = SDL_JOYSTICK_AXIS_MAX;
    if (pressed(SDL_GAMEPAD_BUTTON_DPAD_UP)) axes.y = SDL_JOYSTICK_AXIS_MIN;
    else if (pressed(SDL_GAMEPAD_BUTTON_DPAD_DOWN)) axes.y = SDL_JOYSTICK_AXIS_MAX;
    return RideActions{.cant = pressed(SDL_GAMEPAD_BUTTON_EAST),
                       .jump = pressed(SDL_GAMEPAD_BUTTON_SOUTH), .stick = axes};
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
