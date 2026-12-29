#pragma once
#include "movement.hpp"
#include <cstdint>
#include <optional>

union SDL_Event;
struct SDL_Window;

namespace boarder {
class Installation;
enum class ControlDevice { keyboard, joystick, mouse, automatic };
ControlDevice selected_control_device(const Installation& game);
void select_control_device(ControlDevice device);

class AutomaticRideInput {
public:
    // A connected pad supplies raw stick axes even at rest.
    RideActions sample(RideActions keys, const std::optional<RideActions>& pad);
private:
    bool pad_active_ = false;
};

// DI_Coordinate_Axis retains its position between polls, including on reset.
class MouseCounters {
public:
    void resume(bool primary_down);
    RideActions sample(float dx, float dy, bool primary_down);
private:
    MouseAxes position_{0, 0};
    float fraction_x_ = 0, fraction_y_ = 0;
    bool jumping_ = false, wait_for_release_ = false;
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
    bool stale_menu_button(const SDL_Event& event) const { return release_.rejects_menu_button(event); }
    RideActions actions();
private:
    SDL_Window* window_;
    MouseCounters counters_;
    MouseCaptureRelease release_;
    bool captured_ = false;
};
} // namespace boarder
