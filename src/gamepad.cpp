#include "gamepad.hpp"
#include "simulation_clock.hpp"
#include <SDL3/SDL_init.h>
#include <algorithm>
#include <cmath>
#include <iostream>

namespace boarder {
namespace {
constexpr int menu_axis_release = 8192;
} // namespace

bool gamepad_connected() { return SDL_HasGamepad(); }

Gamepad::Gamepad() : initialized_(SDL_InitSubSystem(SDL_INIT_GAMEPAD)) {
    if (initialized_) connect();
    else std::cerr << "Gamepad unavailable: " << SDL_GetError() << '\n';
}

Gamepad::~Gamepad() {
    if (device_) disconnect();
    if (initialized_) SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
}

void Gamepad::stop_rumble() {
    if (rumbling_) SDL_RumbleGamepad(device_, 0, 0, 0);
    rumbling_ = false;
}

void Gamepad::clear_vibration() {
    vibration_requests_ = 0;
    stop_rumble();
}

void Gamepad::submit_vibration(float amplitude, float frequency) {
    // Both hosts' 40ebf0 forward the request with old count 11 and clear it.
    constexpr int interval = 12;
    constexpr auto duration_ms = static_cast<Uint32>((interval * SimulationClock::tick).count());
    if (!ride_focused_ || !device_ || ++vibration_requests_ < interval) return;
    vibration_requests_ = 0;
    if (!SDL_GamepadConnected(device_)) return;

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
    } else if (SDL_RumbleGamepad(device_, strength, strength, duration_ms)) {
        rumbling_ = true;
    }
}

void Gamepad::connect() {
    int count = 0;
    auto* devices = SDL_GetGamepads(&count);
    for (int i = 0; i < count; ++i) {
        device_ = SDL_OpenGamepad(devices[i]);
        if (device_) {
            id_ = devices[i];
            sample_held_controls();
            break;
        }
    }
    SDL_free(devices);
}

void Gamepad::disconnect() {
    clear_vibration();
    SDL_CloseGamepad(device_);
    device_ = nullptr;
    id_ = 0;
}

void Gamepad::sample_held_controls() {
    // A held control at launch, on another pad, or after a missed event
    // is not a fresh menu command.
    for (int button = 0; button < SDL_GAMEPAD_BUTTON_COUNT; ++button)
        wait_release_[button] = SDL_GetGamepadButton(device_, static_cast<SDL_GamepadButton>(button));
    // The other pump may have seen the stick pass the entry threshold already.
    const auto held_direction = [](int value) {
        return std::abs(value) < menu_axis_release ? 0 : value < 0 ? -1 : 1;
    };
    horizontal_ = held_direction(SDL_GetGamepadAxis(device_, SDL_GAMEPAD_AXIS_LEFTX));
    vertical_ = held_direction(SDL_GetGamepadAxis(device_, SDL_GAMEPAD_AXIS_LEFTY));
}

void Gamepad::resynchronize() {
    if (!initialized_) return;
    if (device_ && !SDL_GamepadConnected(device_)) disconnect();
    if (device_) sample_held_controls();
    else connect();
}

SDL_Keycode Gamepad::navigation(const SDL_Event& event, Screen screen) {
    if (!initialized_) return SDLK_UNKNOWN;
    if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
        ride_focused_ = false;
        clear_vibration();
    } else if (event.type == SDL_EVENT_WINDOW_FOCUS_GAINED) {
        ride_focused_ = true;
    } else if (event.type == SDL_EVENT_GAMEPAD_ADDED && !device_) {
        connect();
    } else if (event.type == SDL_EVENT_GAMEPAD_REMOVED && device_ && event.gdevice.which == id_) {
        disconnect();
        connect();
    }
    if (!device_) return SDLK_UNKNOWN;
    if (event.type == SDL_EVENT_GAMEPAD_AXIS_MOTION && event.gaxis.which == id_) {
        // Hysteresis is only for discrete menu steps. Riding uses the raw axes.
        const bool vertical = event.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTY;
        if (!vertical && event.gaxis.axis != SDL_GAMEPAD_AXIS_LEFTX) return SDLK_UNKNOWN;
        auto& held = vertical ? vertical_ : horizontal_;
        const int value = event.gaxis.value;
        const int step = value < -16384 ? -1 : value > 16384 ? 1 : 0;
        if (std::abs(value) < menu_axis_release) held = 0;
        if (!step || step == held) return SDLK_UNKNOWN;
        held = step;
        if (screen != Screen::menu && screen != Screen::viewer) return SDLK_UNKNOWN;
        if (vertical) return step < 0 ? SDLK_UP : SDLK_DOWN;
        return step < 0 ? SDLK_LEFT : SDLK_RIGHT;
    }
    if (event.type != SDL_EVENT_GAMEPAD_BUTTON_DOWN && event.type != SDL_EVENT_GAMEPAD_BUTTON_UP) return SDLK_UNKNOWN;
    if (event.gbutton.which != id_) return SDLK_UNKNOWN;
    const auto button = event.gbutton.button;
    if (button >= wait_release_.size()) return SDLK_UNKNOWN;
    if (event.type == SDL_EVENT_GAMEPAD_BUTTON_UP) {
        wait_release_[button] = false;
        return SDLK_UNKNOWN;
    }
    if (wait_release_[button]) return SDLK_UNKNOWN;
    // A menu direction held through Resume must not also steer the rider.
    // Leave continuous ride input alone, including a held jump or cant.
    if (button == SDL_GAMEPAD_BUTTON_SOUTH || button == SDL_GAMEPAD_BUTTON_EAST) {
        if (screen == Screen::ride) return SDLK_UNKNOWN;
        wait_release_[button] = true;
        if (button == SDL_GAMEPAD_BUTTON_EAST) return SDLK_ESCAPE;
        return screen == Screen::viewer || screen == Screen::replay ? SDLK_SPACE : SDLK_RETURN;
    }
    if (button == SDL_GAMEPAD_BUTTON_START || button == SDL_GAMEPAD_BUTTON_BACK) return SDLK_ESCAPE;
    if (screen == Screen::ride || screen == Screen::replay || screen == Screen::finish) {
        if (button == SDL_GAMEPAD_BUTTON_WEST) return SDLK_C;
        if (button == SDL_GAMEPAD_BUTTON_NORTH) return SDLK_BACKSPACE;
        if (button == SDL_GAMEPAD_BUTTON_LEFT_SHOULDER) return SDLK_SPACE;
        return SDLK_UNKNOWN;
    }
    wait_release_[button] = true;
    switch (button) {
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return SDLK_LEFT;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return SDLK_RIGHT;
    case SDL_GAMEPAD_BUTTON_DPAD_UP: return SDLK_UP;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return SDLK_DOWN;
    case SDL_GAMEPAD_BUTTON_WEST: return screen == Screen::viewer ? SDLK_C : SDLK_SPACE;
    case SDL_GAMEPAD_BUTTON_NORTH: return screen == Screen::viewer ? SDLK_H : SDLK_BACKSPACE;
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return screen == Screen::viewer ? SDLK_MINUS : SDLK_PAGEUP;
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return screen == Screen::viewer ? SDLK_EQUALS : SDLK_TAB;
    default: return SDLK_UNKNOWN;
    }
}

std::optional<RideActions> Gamepad::actions(bool window_focused) const {
    if (!device_ || !SDL_GamepadConnected(device_)) return std::nullopt;
    if (!window_focused || !ride_focused_) return RideActions{.stick = StickAxes{0, 0}};
    StickAxes axes{SDL_GetGamepadAxis(device_, SDL_GAMEPAD_AXIS_LEFTX),
                   SDL_GetGamepadAxis(device_, SDL_GAMEPAD_AXIS_LEFTY)};
    const auto pressed = [this](SDL_GamepadButton button) {
        return !wait_release_[button] && SDL_GetGamepadButton(device_, button);
    };
    if (pressed(SDL_GAMEPAD_BUTTON_DPAD_LEFT)) axes.x = SDL_JOYSTICK_AXIS_MIN;
    else if (pressed(SDL_GAMEPAD_BUTTON_DPAD_RIGHT)) axes.x = SDL_JOYSTICK_AXIS_MAX;
    if (pressed(SDL_GAMEPAD_BUTTON_DPAD_UP)) axes.y = SDL_JOYSTICK_AXIS_MIN;
    else if (pressed(SDL_GAMEPAD_BUTTON_DPAD_DOWN)) axes.y = SDL_JOYSTICK_AXIS_MAX;
    return RideActions{.cant = pressed(SDL_GAMEPAD_BUTTON_EAST),
                       .jump = pressed(SDL_GAMEPAD_BUTTON_SOUTH), .stick = axes};
}
} // namespace boarder
