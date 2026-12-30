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
    // Explicit Joystick selection only. Never changes mapped-pad priority.
    void set_raw_navigation(bool enabled);
    bool connected() const;
    bool mapped() const;
    SDL_JoystickID id() const { return id_; }
    // Re-read devices and held controls after another owner has pumped SDL events.
    void resynchronize();
    // Focus loss keeps a connected pad neutral; disconnect permits keyboard fallback.
    std::optional<RideActions> actions(bool window_focused = true) const;
    // Local rides only. Sample successive fixed-step deadlines in SDL nanoseconds.
    void set_ride_sampling(bool enabled);
    std::optional<RideActions> actions_at(Uint64 deadline, bool window_focused = true);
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
    Uint64 sampled_at_ = 0;
    bool raw_navigation_ = false;
    Uint8 hat_ = SDL_HAT_CENTERED;
    struct MenuAxis {
        int direction = 0;
        int ride_direction = 0;
        bool wait_center = false;
        bool wait_seek_center = false;
        void observe(int value, std::optional<Screen> screen);
    };
    struct Button {
        bool down = false;
        bool suppress_ride = false;
    };
    MenuAxis horizontal_, vertical_;
    std::array<Button, SDL_GAMEPAD_BUTTON_COUNT> buttons_{};
    struct RideState {
        Sint16 x = 0, y = 0;
        std::array<bool, SDL_GAMEPAD_BUTTON_COUNT> pressed{};
        RideActions actions() const;
    };
    struct Change {
        Uint64 time;
        Sint16 value;
        Uint8 code;
        bool axis;
    };
    RideState ride_snapshot() const;
    void reset_sampling(Uint64 time = 0);
    void enqueue(Change change);
    void consume_change();
    bool sampling_ = false;
    RideState held_;
    std::array<Change, 512> pending_;
    std::size_t head_ = 0, count_ = 0;
    Uint64 held_since_ = 0;
    bool flight_screen_ = false;
    bool focused_ = true;
    int vibration_requests_ = 0;
    bool rumbling_ = false;
    void refresh_devices(bool sync_controls = false, std::optional<Screen> screen = std::nullopt);
    SDL_Keycode axis_motion(Screen screen, Uint8 code, Sint16 value, Uint64 time);
    SDL_Keycode button_motion(Screen screen, Uint8 code, bool down, Uint64 time);
    SDL_Keycode hat_motion(Screen screen, Uint8 value);
    void disconnect();
    void sample_held_controls(std::optional<Screen> refocus = std::nullopt);
    void apply_vibration(float amplitude, float frequency);
    void stop_rumble();
};
} // namespace boarder
