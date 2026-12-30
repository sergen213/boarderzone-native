#include "controller_name.hpp"
#include "gamepad_navigation.hpp"
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_joystick.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_video.h>
#include <QApplication>
#include <QDialog>
#include <QEventLoop>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPointer>
#include <QPushButton>
#include <QTimer>
#include <QVariant>
#include <QVBoxLayout>
#include <exception>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::logic_error(message);
}

void check_sdl(bool success) {
    if (!success) throw std::runtime_error(SDL_GetError());
}

class VirtualPad {
    SDL_JoystickID id_;
    SDL_Joystick* joystick_;

public:
    explicit VirtualPad(SDL_JoystickType type = SDL_JOYSTICK_TYPE_GAMEPAD) {
        const bool mapped = type == SDL_JOYSTICK_TYPE_GAMEPAD;
        SDL_VirtualJoystickDesc desc{};
        SDL_INIT_INTERFACE(&desc);
        desc.type = type;
        desc.vendor_id = 0xffff;
        desc.product_id = mapped ? 0xb02e : 0xb02f;
        desc.naxes = mapped ? SDL_GAMEPAD_AXIS_COUNT : 2;
        desc.nbuttons = mapped ? SDL_GAMEPAD_BUTTON_COUNT : 2;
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
        if (id_) SDL_DetachVirtualJoystick(id_);
    }

    bool mapped() const { return SDL_IsGamepad(id_); }

    void detach() {
        check_sdl(SDL_DetachVirtualJoystick(id_));
        id_ = 0;
    }

    void button(SDL_GamepadButton code, bool down) const {
        check_sdl(SDL_SetJoystickVirtualButton(joystick_, code, down));
        SDL_UpdateJoysticks();
    }

    bool pressed(SDL_GamepadButton code) const {
        return SDL_GetJoystickButton(joystick_, code);
    }

    void tap(SDL_GamepadButton code) const {
        button(code, true);
        button(code, false);
    }

    void stick(Sint16 value) const {
        check_sdl(SDL_SetJoystickVirtualAxis(joystick_, SDL_GAMEPAD_AXIS_LEFTY, value));
        SDL_UpdateJoysticks();
    }
};

template <class Condition>
void await(Condition condition, const char* message, int timeout_ms = 1500) {
    if (condition()) return;
    QEventLoop loop;
    QTimer observe;
    QObject::connect(&observe, &QTimer::timeout, &loop, [&] {
        if (condition()) loop.quit();
    });
    const QPointer<QWidget> initial_modal = QApplication::activeModalWidget();
    bool timed_out = false;
    QTimer timeout;
    QObject::connect(&timeout, &QTimer::timeout, &loop, [&] {
        timed_out = true;
        // Quitting this loop alone cannot unwind a dialog that opened a
        // nested exec() in the middle of a controller command.
        if (auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            dialog && dialog != initial_modal.data())
            dialog->reject();
        loop.quit();
    });
    timeout.start(timeout_ms);
    observe.start(1);
    loop.exec();
    require(!timed_out && condition(), message);
}

class KeyDeliveries final : public QObject {
    const QWidget& window_;
    int count_ = 0;

    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() == QEvent::KeyPress || event->type() == QEvent::KeyRelease) {
            const auto* target = qobject_cast<QWidget*>(watched);
            if (target && target->window() == &window_) ++count_;
        }
        return false;
    }

public:
    explicit KeyDeliveries(const QWidget& window) : window_(window) { qApp->installEventFilter(this); }
    int count() const { return count_; }
};

template <class Script>
void drive_name_editor(const VirtualPad& pad, Script script) {
    bool complete = false;
    std::exception_ptr failure;
    QTimer driver;
    QObject::connect(&driver, &QTimer::timeout, &driver, [&] {
        auto* modal = QApplication::activeModalWidget();
        if (!modal) return;
        driver.stop();
        try {
            auto* editor = qobject_cast<QDialog*>(modal);
            require(editor && editor->objectName() == "controllerNameEditor",
                    "X opened a different modal instead of the player-name editor");
            editor->activateWindow();
            await([&] { return QApplication::activeWindow() == editor; },
                  "The controller name editor was not active");
            auto* draft = editor->findChild<QLabel*>("controllerNameDraft");
            require(draft, "The controller name editor did not show the draft");
            KeyDeliveries keys(*editor);
            const auto tap = [&](SDL_GamepadButton button) {
                const auto before = keys.count();
                pad.tap(button);
                await([&] { return keys.count() > before; },
                      "A virtual controller command did not reach the name editor");
            };
            script(*draft, tap);
        } catch (...) {
            failure = std::current_exception();
            modal->close();
        }
        complete = true;
    });
    driver.start(1);
    pad.tap(SDL_GAMEPAD_BUTTON_WEST);
    await([&] { return complete && !QApplication::activeModalWidget(); },
          "X did not open the controller name editor or the editor did not close", 3500);
    if (failure) std::rethrow_exception(failure);
}

void controller_player_name(QDialog& menu, QLineEdit& name, const VirtualPad& pad) {
    name.setProperty(boarder::controller_name_property, true);
    name.setMaxLength(3);
    name.setText("Hi");
    KeyDeliveries parent_keys(menu);
    drive_name_editor(pad, [&](const QLabel& draft, const auto& tap) {
        require(draft.text() == "Hi", "X changed the initial draft");
        tap(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER);
        require(draft.text().isEmpty(), "LB did not clear the draft");
        tap(SDL_GAMEPAD_BUTTON_SOUTH);
        require(draft.text() == "A", "A did not type the initially selected uppercase A");
        tap(SDL_GAMEPAD_BUTTON_WEST);
        tap(SDL_GAMEPAD_BUTTON_SOUTH);
        require(draft.text() == "Aa", "X did not switch the selected A to lowercase");
        tap(SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
        tap(SDL_GAMEPAD_BUTTON_SOUTH);
        require(draft.text() == "Aab", "D-pad Right did not select lowercase b");
        tap(SDL_GAMEPAD_BUTTON_SOUTH);
        require(draft.text() == "Aab", "The draft exceeded the focused field's maximum length");
        tap(SDL_GAMEPAD_BUTTON_NORTH);
        require(draft.text() == "Aa", "Y did not delete the last character");
        require(name.text() == "Hi", "Draft edits reached the field before RB applied them");
        tap(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
    });
    menu.activateWindow();
    await([&] { return menu.isActiveWindow() && name.hasFocus(); },
          "The accepted edit did not return focus to the player name");
    require(name.text() == "Aa", "RB did not apply the mixed-case draft");
    require(parent_keys.count() == 0, "Opening or accepting the edit leaked a key into the parent menu");

    const auto original = QStringLiteral(" \u00c5.o ");
    name.setMaxLength(8);
    name.setText(original);
    drive_name_editor(pad, [&](const QLabel& draft, const auto& tap) {
        require(draft.text() == original, "The draft did not preserve the exact original name");
        tap(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER);
        tap(SDL_GAMEPAD_BUTTON_SOUTH);
        require(draft.text() == "A", "The second edit did not start at uppercase A");
        tap(SDL_GAMEPAD_BUTTON_EAST);
    });
    require(name.text() == original, "B changed the exact original name");
    require(parent_keys.count() == 0, "Canceling the edit leaked a key into the parent menu");
}

void raw_menu(QDialog& menu, QListWidget& riders, const VirtualPad& raw) {
    const int row = riders.currentRow();
    raw.stick(-24000);
    raw.stick(0);
    await([] { return !SDL_HasEvent(SDL_EVENT_JOYSTICK_AXIS_MOTION); },
          "The menu stopped polling the unselected stick");

    // A tap already in SDL must neither dismiss the menu nor swallow
    // the first fresh direction when Joystick becomes the chosen device.
    raw.tap(SDL_GAMEPAD_BUTTON_EAST);
    boarder::set_raw_gamepad_navigation(true);
    require(SDL_HasEvent(SDL_EVENT_JOYSTICK_BUTTON_DOWN), "Changing devices pumped SDL inside Controls");
    raw.stick(24000);
    raw.stick(0);
    raw.stick(24000);
    raw.stick(0);
    await([&] { return riders.currentRow() != row; }, "Joystick selection did not enable the raw stick");
    require(menu.isVisible() && riders.currentRow() == row + 1, "A stale or simultaneous raw command leaked");

    KeyDeliveries parent_keys(menu);
    QDialog dialog(&menu);
    QVBoxLayout layout(&dialog);
    QPushButton select("Keyboard");
    layout.addWidget(&select);
    int clicks = 0;
    QObject::connect(&select, &QPushButton::clicked, &dialog, [&] {
        ++clicks;
        boarder::set_raw_gamepad_navigation(false);
    });
    dialog.setModal(true);
    dialog.show();
    dialog.activateWindow();
    select.setFocus();
    await([&] { return QApplication::activeModalWidget() == &dialog && select.hasFocus(); },
          "No focused raw joystick dialog");
    raw.tap(SDL_GAMEPAD_BUTTON_SOUTH);
    raw.tap(SDL_GAMEPAD_BUTTON_EAST);
    await([&] { return clicks != 0; }, "Raw button 0 did not operate the focused modal button");
    raw.tap(SDL_GAMEPAD_BUTTON_SOUTH);
    raw.tap(SDL_GAMEPAD_BUTTON_EAST);
    await([] { return !SDL_HasEvent(SDL_EVENT_JOYSTICK_BUTTON_DOWN); },
          "Opting out inside the modal stopped joystick polling");
    require(dialog.isVisible() && clicks == 1, "Raw navigation survived a switch to Keyboard");

    boarder::set_raw_gamepad_navigation(true);
    dialog.setProperty("capturingKeyboard", true);
    raw.tap(SDL_GAMEPAD_BUTTON_SOUTH);
    raw.tap(SDL_GAMEPAD_BUTTON_EAST);
    await([&] { return !dialog.isVisible(); }, "Raw cancel was blocked by keyboard capture");
    require(clicks == 1 && !parent_keys.count(), "Raw input activated a binding or reached the covered menu");

    menu.activateWindow();
    riders.setFocus();
    await([&] { return menu.isActiveWindow() && riders.hasFocus(); }, "Raw cancel did not restore the menu");
    raw.stick(-24000);
    raw.stick(0);
    await([&] { return riders.currentRow() == row; }, "Raw navigation did not resume after modal cancel");
}

void virtual_menu() {
    boarder::install_gamepad_navigation();
    QDialog menu;
    QVBoxLayout layout(&menu);
    QListWidget riders;
    for (int i = 1; i <= 8; ++i) riders.addItem(QString::number(i));
    QPushButton change_name("Edit name");
    QLineEdit name("Rider");
    layout.addWidget(&riders);
    layout.addWidget(&change_name);
    layout.addWidget(&name);
    QObject::connect(&change_name, &QPushButton::clicked, &name, [&] {
        if (change_name.text() == "Edit name") change_name.setText("Confirm name edit");
        else name.setFocus();
    });
    menu.show();
    menu.activateWindow();
    riders.setFocus();
    riders.setCurrentRow(3);
    await([&] { return menu.isActiveWindow() && riders.hasFocus() &&
                       QApplication::applicationState() == Qt::ApplicationActive; },
          "No active Qt menu for virtual controller input");
    require(!boarder::gamepad_connected(), "The Qt menu reported a controller before hotplug");
    VirtualPad raw(SDL_JOYSTICK_TYPE_FLIGHT_STICK);
    require(!raw.mapped(), "The virtual raw joystick unexpectedly has a gamepad mapping");
    await(boarder::gamepad_connected, "The Qt menu did not see the raw joystick attach");
    raw_menu(menu, riders, raw);

    VirtualPad pad;
    // Let the menu consume the attachment before injecting a fresh edge.
    await([] { return !SDL_HasEvent(SDL_EVENT_JOYSTICK_ADDED) && !SDL_HasEvent(SDL_EVENT_GAMEPAD_ADDED); },
          "The running menu did not consume the mapped pad's attachment");
    // Focus moves to the native render child and back while a race is live.
    // Qt cannot drain the game's controller edges, or replay them on return.
    boarder::set_race_input_active(true);
    pad.tap(SDL_GAMEPAD_BUTTON_DPAD_DOWN);
    boarder::set_raw_gamepad_navigation(false);
    boarder::set_raw_gamepad_navigation(true);
    change_name.setFocus();
    riders.setFocus();
    require(SDL_HasEvent(SDL_EVENT_GAMEPAD_BUTTON_DOWN), "A Qt focus change stole the ride's gamepad input");
    SDL_Event lost{};
    lost.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    check_sdl(SDL_PushEvent(&lost));
    boarder::set_race_input_active(false);
    require(!SDL_HasEvent(SDL_EVENT_GAMEPAD_BUTTON_DOWN) && riders.currentRow() == 3,
            "The ride's last controller command was delivered to the returning menu");
    raw.tap(SDL_GAMEPAD_BUTTON_EAST);
    pad.button(SDL_GAMEPAD_BUTTON_DPAD_UP, true);
    await([&] { return riders.currentRow() == 2; },
          "A mapped pad hotplugged into the running menu did not take over from the raw joystick");
    pad.stick(24000);
    boarder::set_raw_gamepad_navigation(false);
    await([&] { return riders.currentRow() == 3; }, "Opting out interfered with a mapped stick command");
    pad.stick(26500);
    pad.button(SDL_GAMEPAD_BUTTON_DPAD_DOWN, true);
    await([&] { return riders.currentRow() >= 4; }, "D-pad did not move selection down");
    require(riders.currentRow() == 4, "Jitter repeated a held stick command");

    // An in-process ride shares SDL's event queue, not the Qt bridge's latches.
    menu.setEnabled(false);
    pad.button(SDL_GAMEPAD_BUTTON_DPAD_UP, false);
    pad.button(SDL_GAMEPAD_BUTTON_DPAD_DOWN, false);
    pad.stick(-24000);
    pad.stick(-12000);
    SDL_Event event;
    while (SDL_PollEvent(&event)) { }
    menu.setEnabled(true);
    riders.setFocus();
    pad.stick(-26500);
    pad.button(SDL_GAMEPAD_BUTTON_DPAD_DOWN, true);
    await([&] { return riders.currentRow() == 5; },
          "Returning from a ride replayed the stick or lost a fresh D-pad press");
    pad.button(SDL_GAMEPAD_BUTTON_DPAD_DOWN, false);
    pad.stick(0);
    pad.stick(-24000);
    await([&] { return riders.currentRow() == 4; }, "Centering did not rearm the stick after the handoff");
    pad.stick(0);

    // A hidden render window makes SDL filter background presses before
    // they even reach the joystick state. Qt still has the active menu.
    check_sdl(SDL_InitSubSystem(SDL_INIT_VIDEO));
    auto* render = SDL_CreateWindow("Unfocused render child", 64, 64, SDL_WINDOW_HIDDEN);
    check_sdl(render != nullptr);
    require(!SDL_GetKeyboardFocus(), "The dummy render window unexpectedly acquired keyboard focus");
    const auto blocked_press = [](const VirtualPad& device, const char* message) {
        device.button(SDL_GAMEPAD_BUTTON_DPAD_DOWN, true);
        require(!device.pressed(SDL_GAMEPAD_BUTTON_DPAD_DOWN), message);
        device.button(SDL_GAMEPAD_BUTTON_DPAD_DOWN, false);
    };
    blocked_press(pad, "SDL did not filter background input before render child registration");
    boarder::set_menu_input_window(render);
    pad.button(SDL_GAMEPAD_BUTTON_DPAD_DOWN, true);
    require(pad.pressed(SDL_GAMEPAD_BUTTON_DPAD_DOWN), "SDL dropped the active Qt menu's press");
    pad.button(SDL_GAMEPAD_BUTTON_DPAD_DOWN, false);
    await([&] { return riders.currentRow() == 5; }, "The unfocused render child blocked Qt navigation");

    menu.setEnabled(false);
    blocked_press(pad, "Disabling the menu left background controller input enabled");
    menu.setEnabled(true);
    riders.setFocus();
    boarder::set_race_input_active(true);
    blocked_press(pad, "An unfocused ride inherited the menu's background controller input");
    boarder::set_race_input_active(false);
    pad.tap(SDL_GAMEPAD_BUTTON_DPAD_UP);
    await([&] { return riders.currentRow() == 4; }, "The returning menu lost its first controller press");

    change_name.setFocus();
    pad.button(SDL_GAMEPAD_BUTTON_SOUTH, true);
    pad.button(SDL_GAMEPAD_BUTTON_WEST, true);
    await([&] { return change_name.text() == "Confirm name edit"; }, "Confirm did not open the prompt");
    require(!name.hasFocus(), "One gamepad sample opened and answered the confirmation");
    pad.button(SDL_GAMEPAD_BUTTON_SOUTH, false);
    pad.button(SDL_GAMEPAD_BUTTON_WEST, false);

    pad.button(SDL_GAMEPAD_BUTTON_SOUTH, true);
    pad.button(SDL_GAMEPAD_BUTTON_NORTH, true);
    await([&] { return name.hasFocus(); }, "Confirm did not focus the name editor");
    require(name.text() == "Rider", "The confirm sample also erased text in the new focus");
    pad.button(SDL_GAMEPAD_BUTTON_SOUTH, false);
    pad.button(SDL_GAMEPAD_BUTTON_NORTH, false);
    pad.button(SDL_GAMEPAD_BUTTON_NORTH, true);
    await([&] { return name.text() != "Rider"; }, "Fresh backspace did not reach the name editor");
    require(name.text() == "Ride", "Name editor received an extra backspace");
    pad.button(SDL_GAMEPAD_BUTTON_NORTH, false);
    pad.tap(SDL_GAMEPAD_BUTTON_WEST);
    await([&] { return name.text() == "Ride "; }, "X did not remain Space in a non-opt-in field");

    controller_player_name(menu, name, pad);
    const auto edited_name = name.text();
    QDialog capture(&menu);
    QVBoxLayout capture_layout(&capture);
    QLineEdit binding;
    binding.setProperty(boarder::controller_name_property, true);
    capture_layout.addWidget(&binding);
    capture.setProperty("capturingKeyboard", true);
    capture.setModal(true);
    capture.show();
    capture.activateWindow();
    binding.setFocus();
    await([&] { return QApplication::activeModalWidget() == &capture && binding.hasFocus(); },
          "No active keyboard capture dialog");
    QKeyEvent keyboard(QEvent::KeyPress, Qt::Key_A, Qt::NoModifier, "a");
    QApplication::sendEvent(&binding, &keyboard);
    pad.button(SDL_GAMEPAD_BUTTON_WEST, true);
    pad.button(SDL_GAMEPAD_BUTTON_NORTH, true);
    pad.button(SDL_GAMEPAD_BUTTON_EAST, true);
    await([&] { return !capture.isVisible(); }, "Gamepad cancel did not dismiss keyboard capture");
    require(binding.text() == "a", "The gamepad edited keyboard capture instead of leaving it to the keyboard");
    require(name.text() == edited_name, "Keyboard capture did not isolate the covered menu");

    menu.activateWindow();
    riders.setFocus();
    await([&] { return menu.isActiveWindow() && riders.hasFocus(); },
          "The rider list did not regain focus after keyboard capture");
    const int row = riders.currentRow();
    pad.button(SDL_GAMEPAD_BUTTON_DPAD_DOWN, true);
    await([&] { return riders.currentRow() == row + 1; }, "The attached pad stopped navigating after capture");
    pad.button(SDL_GAMEPAD_BUTTON_DPAD_DOWN, false);
    pad.button(SDL_GAMEPAD_BUTTON_DPAD_DOWN, true);
    pad.detach();
    await(boarder::gamepad_connected, "Removing the mapped pad did not restore the still-connected raw joystick");
    raw.detach();
    await([] { return !boarder::gamepad_connected(); }, "The Qt menu kept reporting a controller after the last removal");

    // A fresh action on the replacement is an event-loop barrier for the
    // queued press from the disconnected pad.
    const VirtualPad replacement;
    await(boarder::gamepad_connected, "The Qt menu did not see the replacement gamepad");
    require(riders.currentRow() == row + 1, "Disconnect delivered an extra rider selection");
    replacement.button(SDL_GAMEPAD_BUTTON_DPAD_UP, true);
    await([&] { return riders.currentRow() == row; }, "The replacement pad did not navigate exactly once");
    replacement.button(SDL_GAMEPAD_BUTTON_DPAD_UP, false);
    boarder::set_menu_input_window(nullptr);
    blocked_press(replacement, "Unregistering the render child left background controller input enabled");
    SDL_DestroyWindow(render);
}
} // namespace

int main(int argc, char** argv) try {
    // Match only our virtual devices and keep the render child off the desktop.
    check_sdl(SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE));
    check_sdl(SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "0"));
    check_sdl(SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_HIDAPI, "0", SDL_HINT_OVERRIDE));
    check_sdl(SDL_SetHintWithPriority(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT,
                                    "0xffff/0xb02e,0xffff/0xb02f", SDL_HINT_OVERRIDE));
    check_sdl(SDL_Init(SDL_INIT_GAMEPAD));
    {
        QApplication application(argc, argv);
        application.setQuitOnLastWindowClosed(false);
        virtual_menu();
    }
    SDL_Quit();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    SDL_Quit();
    return 1;
}
