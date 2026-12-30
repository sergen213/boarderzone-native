#pragma once
#include <SDL3/SDL_hints.h>
#include <optional>
#include <string>

struct SDL_Window;

namespace boarder {
// A Qt window can have focus without SDL ever receiving a keyboard enter.
// Menu navigation and the hosted ride own this override at disjoint times.
class QtGamepadFocus {
public:
    QtGamepadFocus();
    ~QtGamepadFocus();
    QtGamepadFocus(const QtGamepadFocus&) = delete;
    QtGamepadFocus& operator=(const QtGamepadFocus&) = delete;
private:
    std::optional<std::string> previous_;
    std::optional<SDL_HintPriority> priority_;
};

// Install once after constructing QApplication. The application owns the device.
void install_gamepad_navigation();
// GUI thread, including before installation. Only explicit Joystick opts in.
void set_raw_gamepad_navigation(bool enabled);
// Register the persistent SDL input wrapper; unregister before destroying it.
void set_menu_input_window(SDL_Window* window);
// A course window is the sole SDL event consumer until its renderer closes.
void set_race_input_active(bool active);
bool gamepad_connected();
} // namespace boarder
