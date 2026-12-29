#include "keyboard_menu.hpp"
#include "menu_art.hpp"
#include <QApplication>
#include <QFocusEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>
#include <QWidget>
#include <algorithm>
#include <exception>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;

void require(bool ok, const char* message) {
    if (!ok) throw std::logic_error(message);
}

void check_installation(const fs::path& root) {
    Installation game(root);
    QSettings preferences("boarderzone-native", "viewer");
    preferences.setValue("controls/device", "Keyboard");
    const auto saved_device = [&] { return preferences.value("controls/device").toString(); };
    QWidget parent;
    parent.resize(768, 576);
    parent.show();
    const auto strings = menu_captions(game);
    const auto controls = menu_selection_page(game, strings, "ID_OPTIONS_CONTROLS");
    const auto keys = menu_selection_page(game, strings, "ID_OPTIONS_CONTROLS_KBD");
    const auto templates = read_settings(game.require("data/main_menu/templates/page_list.txt"));
    MenuFilms films;
    MenuBackdrop backdrop(game, controls.background_template, films, &parent,
                          block(templates, controls.background_template));
    MenuSprites sprites;
    const auto bounds = [&](const MenuSelectionPage& page, std::string_view id) {
        const auto item = std::ranges::find_if(page.controls, [&](const auto& control) {
            return control.id == id || control.kind == id;
        });
        if (item == page.controls.end()) throw std::logic_error("Missing stock control: " + std::string(id));
        if (!sprites.contains(item->mesh)) load_menu_sprites(sprites, game, item->mesh);
        return sprites.at(item->mesh).bounds({item->position.x, item->position.y});
    };
    const auto keyboard = bounds(controls, "ID_CONTROL_DEVICE_SELECTION_KEYBOARD");
    const auto joystick = bounds(controls, "ID_CONTROL_DEVICE_SELECTION_JOYSTICK");
    if (!sprites.contains("radio")) load_menu_sprites(sprites, game, "radio");
    const auto automatic = sprites.at("radio").bounds({380, 496}).center();
    const auto configure = bounds(controls, "ID_OPTIONS_CONTROLS_KBD").center();
    const auto jump = bounds(keys, "Keyboard_Configurer").center();

    int presses = 0, focuses = 0;
    const ControlCuePlayer play = [&](bool pressed) { ++(pressed ? presses : focuses); };
    std::exception_ptr failure;
    QTimer::singleShot(0, &parent, [&] {
        auto* dialog = QApplication::activeModalWidget();
        try {
            require(dialog && dialog->parentWidget() == &parent, "Controls did not open a modal dialog");
            const auto scale = std::min(dialog->width() / 1024., dialog->height() / 768.);
            QTransform canvas;
            canvas.translate((dialog->width() - 1024 * scale) / 2, (dialog->height() - 768 * scale) / 2);
            canvas.scale(scale, scale);
            const auto snapshot = [&](const QRectF& region) {
                return dialog->grab(canvas.mapRect(region).toAlignedRect()).toImage();
            };
            const auto mouse = [&](QEvent::Type type, QPointF point, Qt::MouseButton button, Qt::MouseButtons buttons) {
                const auto local = canvas.map(point);
                QMouseEvent event(type, local, dialog->mapToGlobal(local), button, buttons, Qt::NoModifier);
                QApplication::sendEvent(dialog, &event);
            };
            const auto move = [&](QPointF point, Qt::MouseButtons buttons = Qt::NoButton) {
                mouse(QEvent::MouseMove, point, Qt::NoButton, buttons);
            };
            const auto down = [&](QPointF point) { mouse(QEvent::MouseButtonPress, point, Qt::LeftButton, Qt::LeftButton); };
            const auto up = [&](QPointF point) { mouse(QEvent::MouseButtonRelease, point, Qt::LeftButton, Qt::NoButton); };
            const auto key = [&](int code, bool repeat = false, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
                QKeyEvent event(QEvent::KeyPress, code, modifiers, {}, repeat);
                QApplication::sendEvent(dialog, &event);
            };
            const auto capturing = [&] { return dialog->property("capturingKeyboard").toBool(); };
            const QPointF outside(2, 2);

            // Stock device radios use the same focus art whether checked or
            // not. Observe the displaced choice while focus is on the candidate.
            move(configure);
            const auto joystick_unchecked = snapshot(joystick);
            move(joystick.center());
            const auto keyboard_checked = snapshot(keyboard);
            const int initial_presses = presses;
            down(joystick.center());
            const auto keyboard_raised = snapshot(keyboard);
            require(presses == initial_presses + 1, "Press did not play the radio cue exactly once");
            require(saved_device() == "Keyboard", "Press saved the tentative radio");
            require(keyboard_checked != keyboard_raised, "Press did not raise the previous radio artwork");
            move(outside, Qt::LeftButton);
            require(presses == initial_presses + 2 && snapshot(keyboard) == keyboard_checked,
                    "Leaving the pressed radio did not lower the previous choice");
            move(joystick.center(), Qt::LeftButton);
            require(presses == initial_presses + 3 && snapshot(keyboard) == keyboard_raised &&
                    saved_device() == "Keyboard", "Reentering did not restore the pending choice and cue");
            move(outside, Qt::LeftButton);
            up(outside);
            require(presses == initial_presses + 4 && saved_device() == "Keyboard" &&
                    snapshot(keyboard) == keyboard_checked, "An outside release selected a device or replayed the cue");

            down(joystick.center());
            QFocusEvent focus_out(QEvent::FocusOut, Qt::ActiveWindowFocusReason);
            QApplication::sendEvent(dialog, &focus_out);
            require(snapshot(keyboard) == keyboard_checked, "Focus loss did not restore the previous choice");
            up(joystick.center());
            require(saved_device() == "Keyboard", "A stale release after focus loss changed the device");

            move(keyboard.center());
            const int before_checked = presses;
            down(keyboard.center());
            up(keyboard.center());
            require(presses == before_checked && saved_device() == "Keyboard", "The checked radio responded to another click");

            move(joystick.center());
            down(joystick.center());
            up(joystick.center());
            require(presses == before_checked + 1 && saved_device() == "Joystick" &&
                    snapshot(keyboard) == keyboard_raised, "An inside release did not latch the preview without another cue");

            const int before_navigation = focuses;
            key(Qt::Key_Left);
            require(focuses == before_navigation + 1 && presses == before_checked + 1 && saved_device() == "Joystick",
                    "Arrow navigation changed the device instead of just moving focus");
            const auto joystick_checked = snapshot(joystick);
            require(joystick_checked != joystick_unchecked, "The committed radio did not show its checked artwork off focus");
            down(keyboard.center());
            require(snapshot(joystick) == joystick_unchecked && saved_device() == "Joystick",
                    "Pressing the other radio did not raise the committed joystick");
            move(outside, Qt::LeftButton);
            up(outside);
            require(snapshot(joystick) == joystick_checked && saved_device() == "Joystick",
                    "Cancel did not restore the committed joystick artwork");
            const int before_keyboard = presses;
            key(Qt::Key_Return);
            key(Qt::Key_Return, true);
            key(Qt::Key_Return);
            require(presses == before_keyboard + 1 && saved_device() == "Keyboard" &&
                    snapshot(joystick) == joystick_unchecked, "Keyboard activation did not replace the choice exactly once");

            down(automatic);
            require(saved_device() == "Keyboard", "Pressing Auto committed it before release");
            up(automatic);
            require(saved_device() == "Auto", "Clicking Auto did not replace forced Keyboard");

            down(joystick.center());
            up(joystick.center());
            require(saved_device() == "Joystick", "Auto could not be replaced by forced Joystick");
            move(keyboard.center());
            key(Qt::Key_Down);
            require(saved_device() == "Joystick", "Moving focus toward Auto changed the device");
            key(Qt::Key_Return);
            require(saved_device() == "Auto", "Arrow and Enter did not replace forced Joystick with Auto");

            down(keyboard.center());
            up(keyboard.center());
            require(saved_device() == "Keyboard", "Auto could not be replaced by forced Keyboard");

            down(joystick.center());
            move(configure, Qt::LeftButton);
            key(Qt::Key_Return);
            up(jump);
            require(!capturing() && saved_device() == "Keyboard" && !preferences.contains("controls/keyboard"),
                    "A pending radio leaked into the keyboard configurer");
            down(jump);
            require(capturing(), "The stock Jump row did not acquire keyboard capture on press");
            move(outside, Qt::LeftButton);
            up(outside);
            require(capturing(), "Releasing outside the keyboard row cancelled capture");
            down(joystick.center());
            up(joystick.center());
            require(capturing() && saved_device() == "Keyboard", "Pointer input interrupted a key binding");
            key(Qt::Key_Space);
            const auto with_jump = preferences.value("controls/keyboard").toString();
            require(!capturing() && with_jump.section(',', 0, 0) == "SPACE" &&
                    saved_device() == "Keyboard", "A menu trigger was not stored as the captured Jump key");

            key(Qt::Key_Down);
            key(Qt::Key_Return);
            require(capturing(), "The next keyboard row did not acquire capture");
            key(Qt::Key_Escape);
            require(!capturing() && preferences.value("controls/keyboard").toString() == with_jump,
                    "Cancelling capture changed a keyboard binding");
            key(Qt::Key_Return);
            require(capturing(), "Cancelling capture left Configure instead of keeping the selected row");
            key(Qt::Key_Backspace);
            const auto with_cant = preferences.value("controls/keyboard").toString();
            require(!capturing() && with_cant.section(',', 0, 0) == "SPACE" &&
                    with_cant.section(',', 1, 1) == "BACKSPACE" && with_cant.section(',', 2) == with_jump.section(',', 2),
                    "Backspace was not assigned exclusively to the same row after cancelling capture");
            key(Qt::Key_Return);
            require(capturing(), "Assigning Backspace left Configure");
            key(Qt::Key_Backspace);
            require(!capturing() && preferences.value("controls/keyboard").toString() == with_cant,
                    "Reassigning the same key failed to leave the binding unchanged and finish capture");

            down(jump);
            up(jump);
            key(Qt::Key_End);
            const auto with_end = preferences.value("controls/keyboard").toString();
            require(!capturing() && with_end.section(',', 0, 0) == "END",
                    "The dedicated End key was not saved as navigation");
            down(jump);
            up(jump);
            key(Qt::Key_End, false, Qt::KeypadModifier);
            const auto with_keypad = preferences.value("controls/keyboard").toString();
            require(!capturing() && with_keypad.section(',', 0, 0) == "NUMPAD_1" &&
                    with_keypad.section(',', 1) == with_end.section(',', 1),
                    "Keypad End with Num Lock off did not replace Jump with keypad 1");

            key(Qt::Key_Escape);
            const int before_back = presses;
            key(Qt::Key_Return);
            require(presses == before_back + 1 && !capturing() && saved_device() == "Keyboard",
                    "Leaving keyboard configuration did not restore Configure focus");
        } catch (...) {
            failure = std::current_exception();
        }
        if (dialog) dialog->close();
    });
    show_keyboard_menu(&parent, game, backdrop, backdrop.transition().still_frame(), play);
    if (failure) std::rethrow_exception(failure);
}
} // namespace

int main(int argc, char** argv) try {
    QApplication app(argc, argv);
    QTemporaryDir temporary;
    if (!temporary.isValid() || argc != 2) return 1;
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, temporary.path());
    qunsetenv("BZ_CONTROL_DEVICE");
    qunsetenv("BZ_JOYSTICK");
    qunsetenv("BZ_KEYBOARD");
    const fs::path work(temporary.path().toStdString());
    fs::path root = fs::canonical(argv[1]);
    if (!fs::is_directory(root)) {
        import_game(root, work / "Game", {});
        root = work / "Game";
    }
    check_installation(root);
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
