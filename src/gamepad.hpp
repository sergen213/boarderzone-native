#pragma once
#include "movement.hpp"
#include <SDL3/SDL_events.h>
#include <array>

namespace boarder {
// A mapped pad handles navigation and takes priority over an unmapped ride
// stick. The host owns the SDL pump, not the fixed-step simulation.
class Gamepad {
public:
    enum class Screen { menu, ride, finish, replay, viewer, flight };
    struct Flight {
        float strafe = 0, advance = 0, rise = 0, look_right = 0, look_down = 0;
    };
    Gamepad();
    ~Gamepad();
    Gamepad(const Gamepad&) = delete;
    Gamepad& operator=(const Gamepad&) = delete;
    SDL_Keycode navigation(const SDL_Event& event, Screen screen = Screen::menu);
    bool connected() const;
    bool mapped() const;
    // Re-read devices and held controls after another owner has pumped SDL events.
    void resynchronize();
    // Focus loss keeps a connected pad neutral; disconnect permits keyboard fallback.
    std::optional<RideActions> actions(bool window_focused = true) const;
    Flight flight() const;
    void submit_vibration(float amplitude, float frequency);
    // Mode/ride input reset, not the silent cleanup used for pause or focus loss.
    void reset_feedback();
    void clear_vibration();
private:
    bool initialized_ = false;
    SDL_Gamepad* mapped_ = nullptr;
    SDL_Joystick* raw_ = nullptr;
    SDL_JoystickID id_ = 0;
    struct MenuAxis {
        int direction = 0;
        bool wait_center = false;
        bool wait_seek_center = false;
    };
    struct Button {
        bool down = false;
        bool suppress_ride = false;
    };
    MenuAxis horizontal_, vertical_;
    std::array<Button, SDL_GAMEPAD_BUTTON_COUNT> buttons_{};
    bool flight_screen_ = false;
    bool focused_ = true;
    int vibration_requests_ = 0;
    bool rumbling_ = false;
    void refresh_devices(bool sync_controls = false);
    void disconnect();
    void sample_held_controls(bool suppress_held_ride_buttons = true);
    void apply_vibration(float amplitude, float frequency);
    void stop_rumble();
};
} // namespace boarder
