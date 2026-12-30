#include "ride_device.hpp"
#include "installation.hpp"
#include <QSettings>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_mouse.h>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;
void check(bool condition, const char* why) {
    if (!condition) throw std::logic_error(why);
}

void counters() {
    MouseCounters mouse;
    const auto initial = mouse.sample(40, 60, false);
    check(initial.mouse == MouseAxes{40, 60} && !initial.jump, "Wrong initial DI position");
    check(mouse.sample(-60, 1000, false).mouse == MouseAxes{0, 1023}, "Wrong counter limits");
    check(mouse.sample(1, -1, false).mouse == MouseAxes{1, 1022}, "Overshoot survived readback");
    const auto press = mouse.sample(88, -80, true);
    check(press.jump && press.mouse == MouseAxes{512, 512}, "Motion overrode press recenter");
    check(mouse.sample(-.75f, .5f, true).mouse == MouseAxes{512, 512}, "Partial counts moved early");
    const auto held = mouse.sample(-100.25f, 20.5f, true);
    check(held.jump && held.mouse == MouseAxes{411, 533}, "Held button recentered or lost motion");
    const auto released = mouse.sample(1, -32, false);
    check(!released.jump && released.mouse == MouseAxes{412, 501}, "Release changed counters");
}

void signed_counter_wrap() {
    MouseCounters mouse;
    // The largest signed 32-bit count representable as an SDL float.
    constexpr float delta = 0x1.fffffep30f;
    mouse.sample(127, 128, false);
    check(mouse.sample(delta, delta, false).mouse == MouseAxes{1023, 0}, "DI overflow did not wrap before clamp");
    check(mouse.sample(-1, 1, false).mouse == MouseAxes{1022, 1}, "Clamp did not write back after overflow");
    check(mouse.sample(-0x1p31f, 0x1p31f, false).mouse == MouseAxes{0, 1023},
          "Large negative or SDL-only positive delta changed direction");
}

void focus_and_menu() {
    MouseCounters mouse;
    const auto press = mouse.sample(40, -28, true);
    check(press.jump && press.mouse == MouseAxes{512, 512}, "Jump failed to center");
    check(mouse.sample(84, -130, true).mouse == MouseAxes{596, 382}, "Held motion was not sampled");

    // After focus returns, a held primary can steer but must not re-trigger jump.
    mouse.resume(true);
    const auto refocused = mouse.sample(-16, 28, true);
    check(!refocused.jump && refocused.mouse == MouseAxes{580, 410}, "Refocus recentered a held jump");
    const auto released = mouse.sample(0, 0, false);
    check(released == refocused, "Release after refocus did not preserve the counters");
    check(mouse.sample(39, -20, true) == press, "New press after refocus did not recenter");

    const auto before_restart = mouse.sample(10, -25, true);
    mouse.resume(false);
    const auto restarted = mouse.sample(0, 0, false);
    check(!restarted.jump && restarted.mouse == before_restart.mouse, "Restart lost the hardware counters");

    // Resuming from a replay/menu with the confirmation click still down has the same boundary.
    mouse.resume(true);
    check(mouse.sample(0, 0, true) == restarted, "Menu click also charged jump");
    mouse.sample(0, 0, false);
    check(mouse.sample(1, 2, true) == press, "First new press after menu failed to recenter");
}

constexpr std::uint32_t ride_window = 5;

SDL_Event motion(std::uint64_t time, float dx, float dy) {
    SDL_Event event{};
    event.motion.type = SDL_EVENT_MOUSE_MOTION;
    event.motion.windowID = ride_window;
    event.motion.timestamp = time;
    event.motion.xrel = dx;
    event.motion.yrel = dy;
    return event;
}

SDL_Event primary(std::uint64_t time, bool down) {
    SDL_Event event{};
    event.button.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
    event.button.windowID = ride_window;
    event.button.timestamp = time;
    event.button.button = SDL_BUTTON_LEFT;
    event.button.down = down;
    return event;
}

void mouse_deadlines() {
    MouseHistory mouse;
    mouse.capture(ride_window, 100, false);
    // One pump after a stall. Sum each poll's deltas before clamping either axis.
    mouse.enqueue(motion(100, 1100, -40));
    mouse.enqueue(motion(109, -100, 50));
    mouse.enqueue(motion(110, .75f, .5f));
    mouse.enqueue(motion(111, .25f, .5f));
    mouse.enqueue(motion(130, 80, -30));
    mouse.enqueue(motion(131, -1, 1));
    const auto first = mouse.actions_at(110);
    check(first.mouse == MouseAxes{1000, 10}, "Motion clamped per event or crossed its deadline");
    check(mouse.actions_at(110) == first, "Repeated poll consumed motion twice");
    check(mouse.actions_at(120).mouse == MouseAxes{1001, 11}, "Lost fractional motion between polls");
    check(mouse.actions_at(130).mouse == MouseAxes{1023, 0}, "Late motion missed its inclusive deadline");
    check(mouse.actions_at(140).mouse == MouseAxes{1022, 1}, "Catch-up carried overshoot into the next poll");
}

void mouse_button_snapshots() {
    MouseHistory mouse;
    mouse.capture(ride_window, 100, false);
    mouse.enqueue(motion(101, 30.75f, 50.5f));
    mouse.enqueue(primary(110, true));
    mouse.enqueue(primary(110, false));
    const auto tap = mouse.actions_at(110);
    check(!tap.jump && tap.mouse == MouseAxes{30, 50}, "Between-poll tap charged jump or recentered");

    mouse.enqueue(motion(112, 20, 30));
    mouse.enqueue(primary(115, true));
    mouse.enqueue(motion(120, 40, 50));
    mouse.enqueue(motion(121, 2.25f, 3.5f));
    mouse.enqueue(primary(130, false));
    mouse.enqueue(primary(130, true));
    const auto press = mouse.actions_at(120);
    check(press.jump && press.mouse == MouseAxes{512, 512}, "Press did not discard its whole poll's motion");
    const auto held = mouse.actions_at(130);
    check(held.jump && held.mouse == MouseAxes{514, 515}, "Held poll recentered or inherited pre-press fractions");
}

void mouse_recapture() {
    MouseHistory mouse;
    mouse.capture(ride_window, 100, false);
    mouse.enqueue(motion(110, 40, 50));
    mouse.enqueue(motion(120, 200, 300));
    mouse.enqueue(primary(121, true));
    check(mouse.actions_at(110).mouse == MouseAxes{40, 50}, "Future mouse input leaked into the ride");
    mouse.release();
    mouse.capture(ride_window, 150, true);
    mouse.enqueue(motion(149, 100, 100));
    auto other = primary(150, false);
    other.button.windowID = ride_window + 1;
    mouse.enqueue(other);
    mouse.enqueue(primary(151, true));
    mouse.enqueue(motion(152, 3, -4));
    const auto resumed = mouse.actions_at(160);
    check(!resumed.jump && resumed.mouse == MouseAxes{43, 46}, "Recapture replayed stale motion or armed a held jump");
    mouse.enqueue(primary(161, false));
    mouse.enqueue(primary(162, true));
    const auto fresh = mouse.actions_at(170);
    check(fresh.jump && fresh.mouse == MouseAxes{512, 512}, "Release and fresh press did not rearm after focus");
}

void mouse_restart() {
    MouseHistory mouse;
    mouse.capture(ride_window, 100, false);
    mouse.enqueue(primary(101, true));
    mouse.actions_at(110);
    mouse.enqueue(motion(115, 40, -30));
    check(mouse.actions_at(120).mouse == MouseAxes{552, 482}, "Held motion lost before restart");
    mouse.restart();
    mouse.release();
    mouse.capture(ride_window, 130, true);
    const auto restarted = mouse.actions_at(140);
    check(restarted.jump && restarted.mouse == MouseAxes{512, 512}, "Restart did not sample held primary as fresh");
    mouse.release();
    mouse.capture(ride_window, 150, true);
    mouse.enqueue(motion(155, 2, -3));
    const auto resumed = mouse.actions_at(160);
    check(!resumed.jump && resumed.mouse == MouseAxes{514, 509}, "Restart rearmed a later focus capture");
}

void queued_menu_buttons() {
    const MouseCaptureRelease release{5, 100};
    SDL_Event event{};
    event.button.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    event.button.windowID = 5;
    event.button.timestamp = 99;
    check(!MouseCaptureRelease{}.rejects_menu_button(event), "An uncaptured ride ate the menu click");
    check(release.rejects_menu_button(event), "Old ride press leaked into the menu");
    event.button.type = SDL_EVENT_MOUSE_BUTTON_UP;
    event.button.timestamp = 100;
    check(release.rejects_menu_button(event), "Release at the capture boundary leaked into the menu");
    event.button.windowID = 6;
    check(!release.rejects_menu_button(event), "Capture suppressed another window's button");
    event.button.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    event.button.windowID = 5;
    event.button.timestamp = 101;
    check(!release.rejects_menu_button(event), "New menu press was suppressed");
    event.type = SDL_EVENT_KEY_DOWN;
    check(!release.rejects_menu_button(event), "Capture suppressed a keyboard command");
}

void automatic_ride_input() {
    AutomaticRideInput input;
    const RideActions released{}, centered{.stick = StickAxes{0, 0}},
        jitter{.stick = StickAxes{-205, 380}}, steering{.stick = StickAxes{-25389, 703}},
        cant{.cant = true, .stick = StickAxes{0, 0}}, jump{.jump = true, .stick = StickAxes{0, 0}};
    constexpr std::uint32_t first = 11, replacement = 22;
    check(input.sample(released, centered, first) == released, "Idle pad took over at startup");
    check(input.sample(released, jitter, first) == released, "Idle drift acquired the pad");
    check(input.sample(released, RideActions{.stick = StickAxes{6553, -6553}}, first) == released,
          "Below-threshold diagonal acquired the pad");
    check(input.sample(released, RideActions{.stick = StickAxes{-6553, 6553}}, first) == released,
          "Opposite below-threshold diagonal acquired the pad");

    for (const auto axes : {StickAxes{6554, 0}, StickAxes{-6554, 0},
                            StickAxes{0, 6554}, StickAxes{0, -6554}}) {
        const RideActions deflected{.stick = axes};
        input.sample(released, std::nullopt, 0);
        check(input.sample(released, deflected, first) == deflected, "Intentional axis value did not acquire the pad");
    }
    check(input.sample(released, steering, first) == steering, "Held pad lost raw axes");
    check(input.sample(released, centered, first) == centered, "Centered stick turned into released keys");
    check(input.sample(released, jitter, first) == jitter, "Selected pad lost its raw sample within the dead zone");
    check(input.sample(released, jitter, replacement) == released, "Replacement pad inherited steering without input");
    check(input.sample(released, jump, replacement) == jump, "Replacement pad could not acquire control");
    check(input.sample(released, jitter, replacement) == jitter, "Replacement lost control after Jump");

    for (const auto key : {RideActions{.left = true}, RideActions{.right = true},
                           RideActions{.forward = true}, RideActions{.backward = true},
                           RideActions{.cant = true}, RideActions{.trick = true}, RideActions{.jump = true}}) {
        check(input.sample(released, steering, first) == steering, "Active stick did not take over from released keys");
        check(input.sample(key, jump, first) == key, "Keyboard did not override a pressed pad button");
        check(input.sample(key, steering, first) == key, "Held keyboard action did not override a deflected stick");
        check(input.sample(released, centered, first) == released, "Key release returned to an idle pad");
    }
    check(input.sample(released, cant, first) == cant, "Cant alone did not acquire the pad");
    check(input.sample(released, std::nullopt, 0) == released, "Unplug left a held pad action");
    check(input.sample(released, centered, first) == released, "Reconnected idle pad inherited selection");
    check(input.sample(released, jump, first) == jump, "Jump alone did not acquire the pad");
    const RideActions key{.forward = true};
    check(input.sample(key, std::nullopt, 0) == key, "Unplug lost a held keyboard action");
    check(input.sample(key, steering, first) == key, "Reconnected pad overrode a held keyboard action");
    check(input.sample(released, steering, first) == steering, "Held pad did not take over after the key was released");
}

void preferences() {
    unsetenv("BZ_JOYSTICK");
    unsetenv("BZ_CONTROL_DEVICE");
    auto pattern = (fs::temp_directory_path() / "boarder-devices-XXXXXX").string();
    if (!mkdtemp(pattern.data())) throw std::runtime_error("Cannot create device fixture");
    const fs::path root(pattern);
    struct Cleanup {
        const fs::path& path;
        ~Cleanup() { std::error_code error; fs::remove_all(path, error); }
    } cleanup{root};
    if (setenv("XDG_CONFIG_HOME", root.c_str(), 1) || setenv("XDG_CONFIG_DIRS", root.c_str(), 1))
        throw std::runtime_error("Cannot isolate control preferences");
    const auto saved = root / "Saved_Data";
    fs::create_directory(saved);
    const auto config = saved / "Control_Config.txt";
    std::ofstream(config) << " \tJoystick\r\nMouse\r\n";
    const Installation game(root);
    check(selected_control_device(game) == ControlDevice::joystick, "Did not use just the first installed token");
    check(raw_navigation_selected(game) && !raw_navigation_selected(), "Installed joystick preference escaped its game");
    std::ofstream(config) << "Joystick2";
    check(selected_control_device(game) == ControlDevice::keyboard, "Accepted a device prefix instead of the full name");
    std::ofstream(config) << " \r\n";
    check(selected_control_device(game) == ControlDevice::keyboard, "Empty installed selection prevented keyboard startup");
    std::ofstream(config) << "Mouse\r\n";
    check(selected_control_device(game) == ControlDevice::mouse, "Ignored original mouse selection");
    QSettings("boarderzone-native", "viewer").setValue("controls/device", "Other");
    check(selected_control_device(game) == ControlDevice::mouse, "Corrupt native preference hid the installed choice");
    setenv("BZ_JOYSTICK", "0", 1);
    check(selected_control_device(game) == ControlDevice::keyboard, "Ignored direct keyboard request");
    setenv("BZ_JOYSTICK", "1", 1);
    check(selected_control_device(game) == ControlDevice::joystick, "Ignored direct joystick request");
    select_control_device(ControlDevice::keyboard);
    check(selected_control_device(game) == ControlDevice::keyboard, "Menu could not disable joystick");
    select_control_device(ControlDevice::mouse);
    check(selected_control_device(game) == ControlDevice::mouse, "Menu mouse choice did not reach ride");
    unsetenv("BZ_CONTROL_DEVICE");
    unsetenv("BZ_JOYSTICK");
    check(selected_control_device(game) == ControlDevice::mouse, "Session changed original device file");
    select_control_device(ControlDevice::joystick);
    check(!std::getenv("BZ_CONTROL_DEVICE") && selected_control_device(game) == ControlDevice::joystick,
          "Saved joystick preference was only a session override");
    check(raw_navigation_selected() && raw_navigation_selected(game), "Tools missed a saved joystick selection");
    setenv("BZ_CONTROL_DEVICE", "Invalid", 1);
    check(!raw_navigation_selected() && !raw_navigation_selected(game), "Invalid override activated an unmapped stick");
    bool rejected = false;
    try { (void)selected_control_device(game); } catch (const std::runtime_error&) { rejected = true; }
    check(rejected, "Gameplay accepted an invalid direct device selection");
    setenv("BZ_CONTROL_DEVICE", "Mouse", 1);
    check(selected_control_device(game) == ControlDevice::mouse, "Direct launch ignored the device override");
    select_control_device(ControlDevice::automatic);
    check(selected_control_device(game) == ControlDevice::automatic, "Menu Auto choice did not reach the overridden ride");
    check(!raw_navigation_selected(game) && !raw_navigation_selected(), "Auto left unmapped navigation enabled");
    unsetenv("BZ_CONTROL_DEVICE");
    check(selected_control_device(game) == ControlDevice::joystick, "Direct launch replaced saved device");
    select_control_device(ControlDevice::automatic);
    check(!std::getenv("BZ_CONTROL_DEVICE") && selected_control_device(game) == ControlDevice::automatic,
          "Saved Auto did not override the installed mouse choice");
    check(QSettings("boarderzone-native", "viewer").value("controls/device").toString() == QStringLiteral("Auto"),
          "Auto did not use its native preference name");
    std::string original;
    std::getline(std::ifstream(saved / "Control_Config.txt"), original);
    check(original == "Mouse\r", "Menu changed the user's control config");
}
} // namespace

int main() try {
    counters();
    signed_counter_wrap();
    focus_and_menu();
    mouse_deadlines();
    mouse_button_snapshots();
    mouse_recapture();
    mouse_restart();
    queued_menu_buttons();
    automatic_ride_input();
    preferences();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
