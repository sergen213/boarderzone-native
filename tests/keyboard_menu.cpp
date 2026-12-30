#include "gamepad_navigation.hpp"
#include "keyboard_menu.hpp"
#include "menu_art.hpp"
#include "menu_view.hpp"
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_joystick.h>
#include <QAbstractButton>
#include <QApplication>
#include <QEventLoop>
#include <QFocusEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QMessageBox>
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

void check_sdl(bool ok) {
    if (!ok) throw std::runtime_error(SDL_GetError());
}

class VirtualPad {
    SDL_JoystickID id_;
    SDL_Joystick* joystick_;

public:
    VirtualPad() {
        SDL_VirtualJoystickDesc desc{};
        SDL_INIT_INTERFACE(&desc);
        desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
        desc.vendor_id = 0xffff;
        desc.product_id = 0xb02e;
        desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
        desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
        id_ = SDL_AttachVirtualJoystick(&desc);
        check_sdl(id_ != 0);
        joystick_ = SDL_OpenJoystick(id_);
        if (!joystick_) {
            SDL_DetachVirtualJoystick(id_);
            check_sdl(false);
        }
    }

    ~VirtualPad() {
        SDL_CloseJoystick(joystick_);
        SDL_DetachVirtualJoystick(id_);
    }

    void button(SDL_GamepadButton code, bool down) const {
        check_sdl(SDL_SetJoystickVirtualButton(joystick_, code, down));
        SDL_UpdateJoysticks();
    }

    void tap(SDL_GamepadButton code) const {
        button(code, true);
        button(code, false);
    }
};

template<class Condition>
void await(Condition ready, const char* message) {
    if (ready()) return;
    QEventLoop loop;
    QTimer observe;
    QObject::connect(&observe, &QTimer::timeout, &loop, [&] {
        if (!ready()) return;
        observe.stop();
        // Run after the Qt commands queued by the SDL poll, not just after
        // the originating button events disappeared from the queue.
        QTimer::singleShot(0, &loop, &QEventLoop::quit);
    });
    observe.start(1);
    QTimer::singleShot(1500, &loop, &QEventLoop::quit);
    loop.exec();
    require(!observe.isActive() && ready(), message);
}

class CoveredMenu final : public QWidget {
public:
    int keys = 0;
    void keyPressEvent(QKeyEvent* event) override {
        ++keys;
        QWidget::keyPressEvent(event);
    }
};

void check_installation(const fs::path& root) {
    Installation game(root);
    QSettings preferences("boarderzone-native", "viewer");
    preferences.setValue("controls/device", "Keyboard");
    const auto saved_device = [&] { return preferences.value("controls/device").toString(); };
    CoveredMenu parent;
    parent.resize(768, 576);
    parent.show();
    const auto strings = menu_captions(game);
    const auto controls = menu_selection_page(game, strings, "ID_OPTIONS_CONTROLS");
    const auto keys = menu_selection_page(game, strings, "ID_OPTIONS_CONTROLS_KBD");
    const auto templates = read_settings(game.require("data/main_menu/templates/page_list.txt"));
    MenuFilms films;
    MenuBackdrop backdrop(game, controls.background_template, films, &parent,
                          block(templates, controls.background_template));
    if (game.files().contains("data/anims/snow.hms")) {
        require(films.contains("data/anims/snow.hms"), "Controls lost the installed snow film");
    } else {
        backdrop.play(false);
        require(films.empty(), "Controls started a diagnostic film behind the keyboard panels");
        QImage strip(2048, 1, QImage::Format_ARGB32);
        strip.fill(Qt::transparent);
        {
            QPainter painter(&strip);
            painter.translate(512, -384);
            backdrop.draw(painter, backdrop.transition().still_frame(), QRectF(-512, 384, 2048, 1));
        }
        for (int x = 0; x < strip.width(); ++x)
            require(strip.pixelColor(x, 0).alpha() == 255, "Controls left a hole in the ink backdrop");
    }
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
    const auto auto_bounds = sprites.at("radio").bounds({380, 496});
    const auto automatic = auto_bounds.center();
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

            // The Auto row crosses the bottom of both stock device planes.
            // Check either side of its left edge and the exposed Joystick art
            // at (740,472) in a 960x720 menu.
            const QPointF exposed(auto_bounds.left() - 1, auto_bounds.top() + 1);
            const QPointF covered(auto_bounds.left() + 1, exposed.y());
            const QPointF stick(740 * 1024. / 960, 472 * 768. / 720);
            require(keyboard.contains(exposed) && keyboard.contains(covered) &&
                    joystick.contains(stick) && !auto_bounds.contains(stick),
                    "Expected stock device icons beside and behind Auto");
            down(exposed);
            up(exposed);
            require(saved_device() == "Keyboard", "Auto blocked the exposed lower edge of Keyboard");
            down(covered);
            up(covered);
            require(saved_device() == "Auto", "Keyboard intercepted a click on the Auto overlay");
            down(stick);
            up(stick);
            require(saved_device() == "Joystick", "Auto blocked the exposed lower edge of Joystick");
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
            {
                const VirtualPad pad;
                const auto active = [](QWidget* window) {
                    return QApplication::activeModalWidget() == window && QApplication::activeWindow() == window &&
                           QApplication::focusWindow() == window->windowHandle() &&
                           QApplication::applicationState() == Qt::ApplicationActive;
                };
                dialog->activateWindow();
                await([&] { return active(dialog) && gamepad_connected(); },
                      "Controls did not acquire the virtual pad");
                const auto unchanged = [&] {
                    return saved_device() == "Keyboard" && preferences.value("controls/keyboard").toString() == with_keypad;
                };
                const int covered_keys = parent.keys;
                down(jump);
                up(jump);
                require(capturing(), "Jump did not start capture with a mapped pad connected");
                for (auto button : {SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_WEST, SDL_GAMEPAD_BUTTON_NORTH,
                                    SDL_GAMEPAD_BUTTON_DPAD_UP, SDL_GAMEPAD_BUTTON_DPAD_DOWN,
                                    SDL_GAMEPAD_BUTTON_DPAD_LEFT, SDL_GAMEPAD_BUTTON_DPAD_RIGHT}) {
                    pad.tap(button);
                    require(SDL_HasEvent(SDL_EVENT_GAMEPAD_BUTTON_DOWN), "Missing mapped pad press during capture");
                    await([] { return !SDL_HasEvent(SDL_EVENT_GAMEPAD_BUTTON_DOWN); },
                          "Controls did not consume the mapped pad press");
                    require(capturing() && unchanged(), "A gamepad command assigned or interrupted keyboard capture");
                }
                pad.button(SDL_GAMEPAD_BUTTON_EAST, true);
                await([&] { return !capturing(); }, "B did not cancel keyboard capture");
                require(active(dialog) && unchanged(), "B left Controls or changed a binding during capture");
                pad.button(SDL_GAMEPAD_BUTTON_EAST, false);
                pad.tap(SDL_GAMEPAD_BUTTON_SOUTH);
                await(capturing, "Fresh A did not recapture the selected row after B");
                key(Qt::Key_End);
                require(!capturing() && preferences.value("controls/keyboard").toString() == with_end,
                        "B moved focus away from Jump before the next assignment");
                down(jump);
                up(jump);
                key(Qt::Key_End, false, Qt::KeypadModifier);
                require(!capturing() && unchanged(), "Jump did not accept keypad End after controller cancellation");

                // Drive the nested question only once it owns keyboard focus.
                // Unwind it on failure so a missing B cannot strand exec().
                down(configure);
                QObject driver;
                bool cancelled = false;
                QTimer::singleShot(0, &driver, [&] {
                    auto* question = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
                    if (!question) return;
                    try {
                        await([&] { return active(question); }, "Restore did not acquire focus");
                        pad.button(SDL_GAMEPAD_BUTTON_EAST, true);
                        await([&] { return !question->isVisible(); }, "B did not dismiss Restore");
                        cancelled = true;
                    } catch (...) {
                        failure = std::current_exception();
                        question->reject();
                    }
                });
                up(configure);
                if (failure) std::rethrow_exception(failure);
                require(cancelled, "Restore confirmation did not open");
                dialog->activateWindow();
                await([&] { return active(dialog); }, "B dismissed Controls together with Restore");
                pad.button(SDL_GAMEPAD_BUTTON_EAST, false);
                down(jump);
                up(jump);
                require(capturing() && unchanged() && parent.keys == covered_keys,
                        "B left Configure, reset custom bindings or reached the covered menu");
                key(Qt::Key_Escape);
            }

            const auto restore = [&](QMessageBox::StandardButton answer) {
                down(configure);
                QTimer::singleShot(0, dialog, [answer] {
                    if (auto* question = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
                        question->button(answer)->click();
                });
                up(configure);
            };
            restore(QMessageBox::No);
            require(!capturing() && preferences.value("controls/keyboard").toString() == with_keypad,
                    "Declining Restore defaults must preserve every custom key");
            restore(QMessageBox::Yes);
            require(!capturing() && saved_device() == "Keyboard" &&
                    preferences.value("controls/keyboard").toString() == "CONTROL,SHIFT,ALT,LEFT,RIGHT,UP,DOWN,CONTROL",
                    "Restore defaults must reset all eight keys without changing the input device");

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

    // The launcher opens the same device page directly, without an intro.
    // Reach the last binding using only the keyboard and keep all riding keys.
    QTimer::singleShot(0, &parent, [&] {
        auto* dialog = QApplication::activeModalWidget();
        if (!dialog) return;
        const auto press = [&](int code) {
            QKeyEvent event(QEvent::KeyPress, code, Qt::NoModifier);
            QApplication::sendEvent(dialog, &event);
        };
        press(Qt::Key_Return);
        for (int i = 0; i < 7; ++i) press(Qt::Key_Down);
        press(Qt::Key_Return);
        press(Qt::Key_M);
        dialog->close();
    });
    show_original_controls(root, {});
    require(preferences.value("controls/keyboard").toString() == "CONTROL,SHIFT,ALT,LEFT,RIGHT,UP,DOWN,M",
            "Launcher Controls must let the player assign Menu independently of Jump");
}
} // namespace

int main(int argc, char** argv) try {
    check_sdl(SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE));
    check_sdl(SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_HIDAPI, "0", SDL_HINT_OVERRIDE));
    check_sdl(SDL_SetHintWithPriority(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT, "0xffff/0xb02e", SDL_HINT_OVERRIDE));
    struct QuitSDL { ~QuitSDL() { SDL_Quit(); } } quit_sdl;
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
    install_gamepad_navigation();
    check_installation(root);
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
