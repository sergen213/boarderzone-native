#include "ride_device.hpp"
#include "installation.hpp"
#include <QSettings>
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
    mouse.resume(true);
    const auto confirm = mouse.sample(0, 0, true);
    check(!confirm.jump && confirm.mouse == released.mouse, "Menu click also charged jump");
    mouse.sample(0, 0, false);
    check(mouse.sample(1, 2, true) == press, "Second press failed to recenter");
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
    check(selected_control_device(Installation(root)) == ControlDevice::keyboard, "Missing preference changed device");
    const auto config = saved / "Control_Config.txt";
    std::ofstream(config) << " \tJoystick\r\nMouse\r\n";
    const Installation game(root);
    check(selected_control_device(game) == ControlDevice::joystick, "Did not use just the first installed token");
    std::ofstream(config) << "Joystick2";
    check(selected_control_device(game) == ControlDevice::keyboard, "Accepted a device prefix instead of the full name");
    std::ofstream(config) << " \r\n";
    check(selected_control_device(game) == ControlDevice::keyboard, "Empty installed selection prevented keyboard startup");
    std::ofstream(config) << "Mouse\r\n";
    check(selected_control_device(game) == ControlDevice::mouse, "Ignored original mouse selection");
    QSettings("boarderzone-native", "viewer").setValue("controls/device", "Other");
    check(selected_control_device(game) == ControlDevice::mouse, "Corrupt native preference hid the installed choice");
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
    setenv("BZ_CONTROL_DEVICE", "Mouse", 1);
    check(selected_control_device(game) == ControlDevice::mouse, "Direct launch ignored the device override");
    select_control_device(ControlDevice::keyboard);
    unsetenv("BZ_CONTROL_DEVICE");
    check(selected_control_device(game) == ControlDevice::joystick, "Direct launch replaced saved device");
    std::string original;
    std::getline(std::ifstream(saved / "Control_Config.txt"), original);
    check(original == "Mouse\r", "Menu changed the user's control config");
}
} // namespace

int main() try {
    counters();
    preferences();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
