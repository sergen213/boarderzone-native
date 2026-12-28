#pragma once
#include "movement.hpp"
#include <SDL3/SDL_events.h>
#include <array>

namespace boarder {
bool gamepad_connected();

// One device owns navigation and steering. The SDL pump stays with the host
// (the Qt event timer or the active view), not the fixed-step simulation.
class Gamepad {
public:
    enum class Screen { menu, ride, finish, replay, viewer };
    Gamepad();
    ~Gamepad();
    Gamepad(const Gamepad&) = delete;
    Gamepad& operator=(const Gamepad&) = delete;
    SDL_Keycode navigation(const SDL_Event& event, Screen screen = Screen::menu);
    // Re-read device and held controls after another owner has pumped SDL events.
    void resynchronize();
    // Focus loss keeps a connected pad neutral; disconnect permits keyboard fallback.
    std::optional<RideActions> actions(bool window_focused = true) const;
    void submit_vibration(float amplitude, float frequency);
    void clear_vibration();
private:
    bool initialized_ = false;
    SDL_Gamepad* device_ = nullptr;
    SDL_JoystickID id_ = 0;
    int horizontal_ = 0, vertical_ = 0;
    std::array<bool, SDL_GAMEPAD_BUTTON_COUNT> wait_release_{};
    bool ride_focused_ = true;
    int vibration_requests_ = 0;
    bool rumbling_ = false;
    void connect();
    void disconnect();
    void sample_held_controls();
    void stop_rumble();
};
} // namespace boarder
