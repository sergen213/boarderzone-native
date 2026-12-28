#include "gamepad_navigation.hpp"
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_joystick.h>
#include <QApplication>
#include <QDialog>
#include <QEventLoop>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QTimer>
#include <QVariant>
#include <QVBoxLayout>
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

    void stick(Sint16 value) const {
        check_sdl(SDL_SetJoystickVirtualAxis(joystick_, SDL_GAMEPAD_AXIS_LEFTY, value));
        SDL_UpdateJoysticks();
    }
};

template <class Condition>
void await(Condition condition, const char* message) {
    if (condition()) return;
    QEventLoop loop;
    QTimer observe;
    QObject::connect(&observe, &QTimer::timeout, &loop, [&] {
        if (condition()) loop.quit();
    });
    QTimer::singleShot(1500, &loop, &QEventLoop::quit);
    observe.start(1);
    loop.exec();
    require(condition(), message);
}

void virtual_menu() {
    const VirtualPad pad;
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

    pad.button(SDL_GAMEPAD_BUTTON_DPAD_UP, true);
    await([&] { return riders.currentRow() == 2; }, "D-pad did not move selection up");
    pad.stick(24000);
    await([&] { return riders.currentRow() == 3; }, "Stick did not move selection down");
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

    QDialog capture(&menu);
    QVBoxLayout capture_layout(&capture);
    QLineEdit binding;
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
    pad.button(SDL_GAMEPAD_BUTTON_NORTH, true);
    pad.button(SDL_GAMEPAD_BUTTON_EAST, true);
    await([&] { return !capture.isVisible(); }, "Gamepad cancel did not dismiss keyboard capture");
    require(binding.text() == "a", "The gamepad edited keyboard capture instead of leaving it to the keyboard");
    require(name.text() == "Ride", "Keyboard capture did not isolate the covered menu");
}
} // namespace

int main(int argc, char** argv) try {
    // Match only our virtual HID and do not bring up an SDL video driver.
    check_sdl(SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_HIDAPI, "0", SDL_HINT_OVERRIDE));
    check_sdl(SDL_SetHintWithPriority(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT, "0xffff/0xb02e", SDL_HINT_OVERRIDE));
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
