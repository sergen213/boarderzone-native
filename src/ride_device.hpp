#pragma once
#include "movement.hpp"

struct SDL_Window;

namespace boarder {
class Installation;
enum class ControlDevice { keyboard, joystick, mouse };
ControlDevice selected_control_device(const Installation& game);
void select_control_device(ControlDevice device);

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

class RideMouse {
public:
    explicit RideMouse(SDL_Window* window) : window_(window) {}
    void capture(bool active);
    RideActions actions();
private:
    SDL_Window* window_;
    MouseCounters counters_;
    bool captured_ = false;
};
} // namespace boarder
