#pragma once
#include "movement.hpp"
#include <cstdint>
#include <deque>
#include <optional>

union SDL_Event;
struct SDL_Window;

namespace boarder {
class Installation;
enum class ControlDevice { keyboard, joystick, mouse, automatic };
ControlDevice selected_control_device(const Installation& game);
// Only the explicit Joystick preference opts into unmapped menu input.
// Tools without an installation can still use a saved or session choice.
bool raw_navigation_selected(const Installation& game);
bool raw_navigation_selected();
void select_control_device(ControlDevice device);

class AutomaticRideInput {
public:
    // First raw stick magnitude past 20% in either direction.
    static constexpr int intentional_deflection = 6554;
    // Only the pad that acquired control supplies raw axes even at rest.
    RideActions sample(RideActions keys, const std::optional<RideActions>& pad, std::uint32_t pad_id);
private:
    std::uint32_t active_pad_ = 0;
};

// DI_Coordinate_Axis retains its position between polls, including on reset.
class MouseCounters {
public:
    void resume(bool primary_down);
    void primary_released() { wait_for_release_ = false; }
    RideActions sample(float dx, float dy, bool primary_down);
private:
    MouseAxes position_{0, 0};
    float fraction_x_ = 0, fraction_y_ = 0;
    bool jumping_ = false, wait_for_release_ = false;
};

// Local play: consume relative input once per simulation deadline.
class MouseHistory {
public:
    void capture(std::uint32_t window_id, std::uint64_t timestamp, bool primary_down);
    void restart() { restarting_ = window_id_ != 0; }
    void release();
    void enqueue(const SDL_Event& event, bool x11 = false);
    RideActions actions_at(std::uint64_t deadline);

private:
    enum class Change { motion, press, release };
    struct Input {
        std::uint64_t time;
        float dx, dy;
        Change change;
    };
    std::deque<Input> pending_;
    MouseCounters counters_;
    std::uint64_t captured_at_ = 0;
    std::uint32_t window_id_ = 0;
    bool primary_down_ = false, restarting_ = false;
};

struct MouseCaptureRelease {
    std::uint32_t window_id = 0;
    std::uint64_t timestamp = 0;

    bool rejects_menu_button(const SDL_Event& event) const;
};

class RideMouse {
public:
    explicit RideMouse(SDL_Window* window) : window_(window) {}
    void capture(bool active);
    void restart() { history_.restart(); }
    void enqueue(const SDL_Event& event) { history_.enqueue(event, x11_); }
    RideActions actions_at(std::uint64_t deadline) { return history_.actions_at(deadline); }
    bool stale_menu_button(const SDL_Event& event) const { return release_.rejects_menu_button(event); }
    // Network play samples the current SDL state, not local catch-up history.
    RideActions actions();
private:
    SDL_Window* window_;
    MouseHistory history_;
    MouseCounters network_counters_;
    MouseCaptureRelease release_;
    bool captured_ = false, x11_ = false;
};
} // namespace boarder
