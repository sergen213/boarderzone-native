#include "ride_device.hpp"
#include "installation.hpp"
#include <QSettings>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_video.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <limits>
#include <optional>
#include <stdexcept>

namespace boarder {
namespace {
constexpr auto device_names = std::to_array({"Keyboard", "Joystick", "Mouse", "Auto"});
constexpr auto preference = "BZ_CONTROL_DEVICE";
constexpr auto device_key = "controls/device";

std::optional<ControlDevice> device_named(std::string_view name) {
    for (unsigned i = 0; i < device_names.size(); ++i)
        if (device_names[i] == name) return static_cast<ControlDevice>(i);
    return {};
}

// DI 10002790 adds a dword; 10001190 reads it as signed and clamps in place.
void move_axis(std::uint16_t& counter, float& fraction, float motion) {
    const float total = fraction + motion;
    const float counts = std::trunc(total);
    fraction = total - counts;
    const double position = double(counter) + counts;
    constexpr double signed_limit = double(std::numeric_limits<std::int32_t>::max()) + 1;
    if (counts < signed_limit && position >= signed_limit) {
        // A valid positive DI delta wrapped negative. Larger SDL-only deltas still saturate.
        counter = 0;
        return;
    }
    counter = std::uint16_t(std::clamp(position, 0., double(MouseAxes::maximum)));
}
} // namespace

ControlDevice selected_control_device(const Installation& game) {
    if (const auto* value = std::getenv(preference)) {
        if (const auto device = device_named(value)) return *device;
        throw std::runtime_error("Expected Keyboard, Joystick, Mouse or Auto for the control device, got: " + std::string(value));
    }
    if (const auto* joystick = std::getenv("BZ_JOYSTICK"))
        return std::string_view(joystick) == "1" ? ControlDevice::joystick : ControlDevice::keyboard;
    // US 44a62d/44d414 and EU 44a61d/44d404 read and write the chosen
    // device, not the keyboard fallback used when a joystick is unplugged.
    QSettings settings("boarderzone-native", "viewer");
    const auto saved = settings.value(device_key);
    if (settings.status() != QSettings::NoError) {
        std::cerr << "Cannot read " << settings.fileName().toStdString() << "; using installed controls.\n";
    } else if (saved.isValid()) {
        const auto name = saved.toString().toStdString();
        if (const auto device = device_named(name)) return *device;
        std::cerr << "Invalid " << device_key << " in " << settings.fileName().toStdString()
                  << "; using installed controls.\n";
    }
    const auto file = game.files().find("saved_data/control_config.txt");
    if (file == game.files().end()) return ControlDevice::automatic;
    // Startup reads a single word (US 44a767). Unlike --inspect, it
    // doesn't validate the rest of the file. An unknown initial name
    // leaves the active device unset, selecting Keyboard (447f6a / 447f5a).
    std::ifstream input(file->second);
    std::string name;
    input.width(sizeof("Joystick")); // One past the longest name, to reject longer prefixes.
    input >> name;
    const auto device = device_named(name).value_or(ControlDevice::keyboard);
    return device == ControlDevice::automatic ? ControlDevice::keyboard : device;
}

void select_control_device(ControlDevice device) {
    const auto* name = device_names[unsigned(device)];
    // A one-off direct launch can still switch devices in the menu, but
    // neither its override nor a subsequent selection should become permanent.
    if (std::getenv(preference) || std::getenv("BZ_JOYSTICK")) {
        if (setenv(preference, name, 1)) throw std::runtime_error("Cannot select control device");
        return;
    }
    QSettings settings("boarderzone-native", "viewer");
    settings.setValue(device_key, QString::fromLatin1(name));
    settings.sync();
    if (settings.status() != QSettings::NoError)
        throw std::runtime_error("Cannot save control device to " + settings.fileName().toStdString());
}

RideActions AutomaticRideInput::sample(RideActions keys, const std::optional<RideActions>& pad) {
    if (!pad || keys.left || keys.right || keys.forward || keys.backward ||
        keys.cant || keys.trick || keys.jump) {
        pad_active_ = false;
        return keys;
    }
    if (!pad_active_) {
        // First raw magnitude past the movement push/crouch threshold (20%)
        // on either side of the signed axis.
        constexpr int intentional_deflection = 6554;
        pad_active_ = pad->cant || pad->jump ||
                      std::abs(pad->stick->x) >= intentional_deflection ||
                      std::abs(pad->stick->y) >= intentional_deflection;
    }
    return pad_active_ ? *pad : keys;
}

void MouseCounters::resume(bool primary_down) {
    // A button held across focus, restart or menu transitions cannot start a jump.
    wait_for_release_ = primary_down;
    jumping_ = false;
}

RideActions MouseCounters::sample(float dx, float dy, bool primary_down) {
    if (!primary_down) wait_for_release_ = false;
    const bool jump = primary_down && !wait_for_release_;
    if (jump && !jumping_) {
        // B 40f2b0 refreshes the device *before* setting both counters to 512.
        position_ = {};
        fraction_x_ = fraction_y_ = 0;
    } else {
        move_axis(position_.x, fraction_x_, dx);
        move_axis(position_.y, fraction_y_, dy);
    }
    jumping_ = jump;
    return {.jump = jump, .mouse = position_};
}

bool MouseCaptureRelease::rejects_menu_button(const SDL_Event& event) const {
    return timestamp && (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_UP) &&
           event.button.windowID == window_id && event.button.timestamp <= timestamp;
}

void RideMouse::capture(bool active) {
    if (active == captured_) return;
    if (!SDL_SetWindowRelativeMouseMode(window_, active)) throw std::runtime_error(SDL_GetError());
    captured_ = active;
    if (active) {
        float dx, dy;
        const auto held = SDL_GetRelativeMouseState(&dx, &dy);
        counters_.resume(held & SDL_BUTTON_LMASK);
    } else {
        // Switching modes discards pending motion, not button events with old ride coordinates.
        release_ = {SDL_GetWindowID(window_), SDL_GetTicksNS()};
    }
}

RideActions RideMouse::actions() {
    if (!captured_) return {};
    float dx, dy;
    const auto held = SDL_GetRelativeMouseState(&dx, &dy);
    return counters_.sample(dx, dy, held & SDL_BUTTON_LMASK);
}
} // namespace boarder
