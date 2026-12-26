#include "gamepad_navigation.hpp"
#include "gamepad.hpp"
#include <QAbstractButton>
#include <QApplication>
#include <QComboBox>
#include <QKeyEvent>
#include <QPointer>
#include <QTimer>
#include <QVariant>
#include <QWindow>

namespace boarder {
namespace {
QWidget* navigation_window(SDL_Keycode key) {
    if (QApplication::applicationState() != Qt::ApplicationActive) return nullptr;
    auto* window = QApplication::activeWindow();
    if (!window || window->isMinimized()) return nullptr;
    if (auto* popup = QApplication::activePopupWidget()) window = popup;
    else if (auto* modal = QApplication::activeModalWidget(); modal && modal != window) return nullptr;
    if (!window->isVisible() || !window->isEnabled()) return nullptr;
    if (key != SDLK_ESCAPE && window->property("capturingKeyboard").toBool()) return nullptr;
    return window;
}

Qt::Key navigation_key(SDL_Keycode key, QWidget* target) {
    switch (key) {
    case SDLK_UP: return Qt::Key_Up;
    case SDLK_DOWN: return Qt::Key_Down;
    case SDLK_LEFT: return Qt::Key_Left;
    case SDLK_RIGHT: return Qt::Key_Right;
    case SDLK_RETURN:
        // The launcher isn't a QDialog: Space operates the focused control
        // rather than relying on a default dialog button.
        if (qobject_cast<QAbstractButton*>(target) || qobject_cast<QComboBox*>(target)) return Qt::Key_Space;
        return Qt::Key_Return;
    case SDLK_ESCAPE: return Qt::Key_Escape;
    case SDLK_SPACE: return Qt::Key_Space;
    case SDLK_BACKSPACE: return Qt::Key_Backspace;
    case SDLK_TAB: return Qt::Key_Tab;
    case SDLK_PAGEUP: return target->isWindow() ? Qt::Key_PageUp : Qt::Key_Backtab;
    case SDLK_PAGEDOWN: return Qt::Key_PageDown;
    default: return Qt::Key_unknown;
    }
}

void send_key(QWidget* window, SDL_Keycode key) {
    QPointer<QWidget> target = window->focusWidget();
    if (!target || target->window() != window) target = window;
    if (!target->isVisible() || !target->isEnabled()) return;
    const auto code = navigation_key(key, target);
    if (code == Qt::Key_unknown) return;
    const auto modifiers = code == Qt::Key_Backtab ? Qt::ShiftModifier : Qt::NoModifier;
    const auto text = code == Qt::Key_Space ? QStringLiteral(" ") : QString();
    QKeyEvent press(QEvent::KeyPress, code, modifiers, text);
    QApplication::sendEvent(target, &press);
    // Press may have destroyed the widget, entered a modal loop or started a race.
    if (!target || target->window() != navigation_window(key)) return;
    QKeyEvent release(QEvent::KeyRelease, code, modifiers, text);
    QApplication::sendEvent(target, &release);
}

class GamepadNavigation final : public QObject {
    Gamepad gamepad_;
    QTimer timer_;
    unsigned focus_epoch_ = 0;

    void poll(bool deliver) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            const auto key = gamepad_.navigation(event);
            if (event.type == SDL_EVENT_GAMEPAD_ADDED || event.type == SDL_EVENT_GAMEPAD_REMOVED) {
                auto* window = QApplication::activeWindow();
                if (window) window->update();
                if (auto* dialog = QApplication::activeModalWidget(); dialog && dialog != window) dialog->update();
            }
            if (event.type == SDL_EVENT_QUIT) {
                // Some entry points run QDialog::exec() without QApplication::exec().
                QCoreApplication::postEvent(qApp, new QEvent(QEvent::Quit));
                deliver = false;
                ++focus_epoch_;
            }
            if (!deliver || key == SDLK_UNKNOWN) continue;
            auto* window = navigation_window(key);
            if (!window) continue;
            // Leave the timer callback before a key can open a nested dialog.
            // Resolve its focus child at delivery so Tab followed by OK works.
            QTimer::singleShot(0, this, [this, origin = QPointer<QWidget>(window), epoch = focus_epoch_, key] {
                if (epoch == focus_epoch_ && origin && origin == navigation_window(key)) send_key(origin, key);
            });
        }
    }

public:
    GamepadNavigation() : QObject(qApp) {
        // Consume held edges and hotplug even while a child has the display.
        // Never replay pending presses when the selector becomes active again.
        const auto reset_focus = [this] {
            ++focus_epoch_;
            poll(false);
        };
        connect(qApp, &QGuiApplication::focusWindowChanged, this, reset_focus);
        connect(qApp, &QGuiApplication::applicationStateChanged, this, reset_focus);
        connect(&timer_, &QTimer::timeout, this, [this] { poll(true); });
        timer_.start(16);
    }
};
} // namespace

void install_gamepad_navigation() {
    new GamepadNavigation;
}
} // namespace boarder
