#pragma once

namespace boarder {
// Install once after constructing QApplication. The application owns the device.
void install_gamepad_navigation();
bool gamepad_connected();
} // namespace boarder
