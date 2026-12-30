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

std::optional<ControlDevice> configured_device(const Installation* game) {
    if (const auto* value = std::getenv(preference)) return device_named(value);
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
    if (!game) return ControlDevice::automatic;
    const auto file = game->files().find("saved_data/control_config.txt");
    if (file == game->files().end()) return ControlDevice::automatic;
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
} // namespace

ControlDevice selected_control_device(const Installation& game) {
    if (const auto device = configured_device(&game)) return *device;
    throw std::runtime_error("Expected Keyboard, Joystick, Mouse or Auto for the control device, got: " +
                             std::string(std::getenv(preference)));
}

bool raw_navigation_selected(const Installation& game) {
    return configured_device(&game) == ControlDevice::joystick;
}

bool raw_navigation_selected() {
    return configured_device(nullptr) == ControlDevice::joystick;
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

RideActions AutomaticRideInput::sample(RideActions keys, const std::optional<RideActions>& pad, std::uint32_t pad_id) {
    // SDL may replace the selected pad between ticks without an unplugged sample.
    if (!pad || keys.left || keys.right || keys.forward || keys.backward ||
        keys.cant || keys.trick || keys.jump ||
        (active_pad_ != pad_id && !pad->cant && !pad->jump &&
         std::abs(pad->stick->x) < intentional_deflection &&
         std::abs(pad->stick->y) < intentional_deflection)) {
        active_pad_ = 0;
        return keys;
    }
    active_pad_ = pad_id;
    return *pad;
}

void MouseCounters::resume(bool primary_down) {
    // A button held across focus or menu transitions cannot start a jump.
    wait_for_release_ = primary_down;
    jumping_ = false;
}

RideActions MouseCounters::sample(float dx, float dy, bool primary_down) {
    if (!primary_down) primary_released();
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

void MouseHistory::capture(std::uint32_t window_id, std::uint64_t timestamp, bool primary_down) {
    pending_.clear();
    window_id_ = window_id;
    captured_at_ = timestamp;
    primary_down_ = primary_down;
    // Both hosts' 40f470 resets prior primary, not axis position, on live retry.
    counters_.resume(primary_down && !restarting_);
    restarting_ = false;
}

void MouseHistory::release() {
    window_id_ = 0;
    pending_.clear();
}

void MouseHistory::enqueue(const SDL_Event& event, bool x11) {
    if (!window_id_) return;
    Input input;
    if (event.type == SDL_EVENT_MOUSE_MOTION) {
        const auto& motion = event.motion;
        if (motion.windowID != window_id_) return;
        input = {motion.timestamp, motion.xrel, motion.yrel, Change::motion};
        // SDL 3.4.22 passes XI_RawMotion.time (X server milliseconds)
        // as SDL nanoseconds. Relative capture flushes pending motion.
        // Date these deltas on receipt; never mix the two clock epochs.
        if (x11 && motion.which != 0 && motion.timestamp <= std::numeric_limits<Uint32>::max())
            input.time = SDL_GetTicksNS();
    } else if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_UP) {
        const auto& button = event.button;
        if (button.windowID != window_id_ || button.button != SDL_BUTTON_LEFT) return;
        input = {button.timestamp, 0, 0, event.type == SDL_EVENT_MOUSE_BUTTON_DOWN ? Change::press : Change::release};
    } else {
        return;
    }
    // The pump that entered relative mode can still deliver pre-capture events.
    if (input.time < captured_at_) return;
    // A button already in this X11 pump must not overtake a restamped delta.
    if (x11 && !pending_.empty()) input.time = std::max(input.time, pending_.back().time);
    if (pending_.empty() || pending_.back().time <= input.time) {
        pending_.push_back(input);
    } else {
        // Preserve delivery order for equal timestamps, including a down/up pair.
        const auto next = std::upper_bound(pending_.begin(), pending_.end(), input.time,
            [](std::uint64_t time, const Input& queued) { return time < queued.time; });
        pending_.insert(next, input);
    }
}

RideActions MouseHistory::actions_at(std::uint64_t deadline) {
    if (!window_id_ || deadline < captured_at_) return {};
    float dx = 0, dy = 0;
    while (!pending_.empty() && pending_.front().time <= deadline) {
        const auto& input = pending_.front();
        if (input.change == Change::motion) {
            dx += input.dx;
            dy += input.dy;
        } else {
            primary_down_ = input.change == Change::press;
            // Rearm a menu-held button even if repressed in this same tick.
            // Only the final level participates in the rider's jump edge.
            if (!primary_down_) counters_.primary_released();
        }
        pending_.pop_front();
    }
    return counters_.sample(dx, dy, primary_down_);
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
        x11_ = std::string_view(SDL_GetCurrentVideoDriver()) == "x11";
        history_.capture(SDL_GetWindowID(window_), SDL_GetTicksNS(), held & SDL_BUTTON_LMASK);
        network_counters_.resume(held & SDL_BUTTON_LMASK);
    } else {
        // Switching modes discards pending motion, not button events with old ride coordinates.
        release_ = {SDL_GetWindowID(window_), SDL_GetTicksNS()};
        history_.release();
    }
}

RideActions RideMouse::actions() {
    if (!captured_) return {};
    float dx, dy;
    const auto held = SDL_GetRelativeMouseState(&dx, &dy);
    return network_counters_.sample(dx, dy, held & SDL_BUTTON_LMASK);
}
} // namespace boarder
