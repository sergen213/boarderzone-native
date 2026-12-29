#pragma once

namespace boarder {
// Install once after constructing QApplication. The application owns the device.
void install_gamepad_navigation();
// A hosted race is the sole SDL event consumer until its renderer closes.
void set_race_input_active(bool active);
bool gamepad_connected();
} // namespace boarder
