#include "gamepad_navigation.hpp"
#include "controller_name.hpp"
#include "gamepad.hpp"
#include <QAbstractButton>
#include <QApplication>
#include <QComboBox>
#include <QEvent>
#include <QKeyEvent>
#include <QLineEdit>
#include <QPointer>
#include <QTimer>
#include <QVariant>
#include <QWindow>
#include <utility>

namespace boarder {
QEvent::Type controller_name_request() {
    static const auto type = static_cast<QEvent::Type>(QEvent::registerEventType());
    return type;
}

namespace {
constexpr auto capture_property = "capturingKeyboard";

QWidget* navigation_window(SDL_Keycode key) {
    if (QApplication::applicationState() != Qt::ApplicationActive) return nullptr;
    auto* popup = QApplication::activePopupWidget();
    auto* window = popup ? popup : QApplication::activeWindow();
    if (!window || window->isMinimized()) return nullptr;
    if (auto* modal = QApplication::activeModalWidget(); modal && modal != window) {
        if (!popup) return nullptr;
        auto* owner = popup->parentWidget();
        while (owner && owner != modal) owner = owner->parentWidget();
        if (!owner) return nullptr;
    }
    if (!window->isVisible() || !window->isEnabled()) return nullptr;
    if (key != SDLK_ESCAPE && window->property(capture_property).toBool()) return nullptr;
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

bool is_menu_action(SDL_Keycode key) {
    return key == SDLK_RETURN || key == SDLK_ESCAPE || key == SDLK_SPACE || key == SDLK_BACKSPACE;
}

class GamepadNavigation final : public QObject {
    Gamepad gamepad_;
    QTimer timer_;
    unsigned focus_epoch_ = 0;
    bool moving_focus_ = false;

    void send_key(QWidget* window, SDL_Keycode key) {
        QPointer<QWidget> target = window->focusWidget();
        if (!target || target->window() != window) target = window;
        if (!target->isVisible() || !target->isEnabled()) return;
        if (key == SDLK_SPACE) {
            // X normally sends Space. Only an active player-name field can
            // claim it; the editor itself uses Space to switch letter case.
            if (auto* field = qobject_cast<QLineEdit*>(target.data());
                field && !field->isReadOnly() && field->property(controller_name_property).toBool()) {
                const auto name = edit_controller_name(window, field->text(), field->maxLength());
                if (name && target && *name != field->text()) field->setText(*name);
                return;
            }
            if (target == window) {
                QEvent request(controller_name_request());
                request.ignore();
                QApplication::sendEvent(window, &request);
                if (request.isAccepted() || !target) return;
            }
        }
        const auto code = navigation_key(key, target);
        if (code == Qt::Key_unknown) return;
        const auto modifiers = code == Qt::Key_Backtab ? Qt::ShiftModifier : Qt::NoModifier;
        const auto text = code == Qt::Key_Space ? QStringLiteral(" ") : QString();
        const auto epoch = focus_epoch_;
        const bool was_moving = std::exchange(moving_focus_, !is_menu_action(key));
        QKeyEvent press(QEvent::KeyPress, code, modifiers, text);
        QApplication::sendEvent(target, &press);
        // A press can leave and return to the same window in a nested loop.
        if (epoch == focus_epoch_ && target && target->window() == navigation_window(key)) {
            QKeyEvent release(QEvent::KeyRelease, code, modifiers, text);
            QApplication::sendEvent(target, &release);
        }
        moving_focus_ = was_moving;
    }

    bool race_input_ = false;
    void poll(bool deliver) {
        if (race_input_) return;
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            const auto key = gamepad_.navigation(event);
            if (event.type == SDL_EVENT_GAMEPAD_ADDED || event.type == SDL_EVENT_GAMEPAD_REMOVED ||
                event.type == SDL_EVENT_JOYSTICK_ADDED || event.type == SDL_EVENT_JOYSTICK_REMOVED) {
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
            // A command can change the page, open a confirmation or begin
            // text entry without changing Qt focus. Do not play the rest
            // of this sample into that new interaction.
            if (is_menu_action(key)) deliver = false;
        }
    }

    void reset_focus() {
        ++focus_epoch_;
        if (race_input_) return;
        poll(false);
        // An in-process ride also pumps SDL. It may have drained the release
        // or disconnect event while the Qt menu was disabled.
        gamepad_.resynchronize();
    }

    bool eventFilter(QObject* object, QEvent* event) override {
        switch (event->type()) {
        case QEvent::EnabledChange:
            if (object == QApplication::activeWindow()) reset_focus();
            break;
        case QEvent::DynamicPropertyChange:
            if (static_cast<QDynamicPropertyChangeEvent*>(event)->propertyName() == capture_property &&
                object == navigation_window(SDLK_ESCAPE))
                reset_focus();
            break;
        case QEvent::Show:
        case QEvent::Hide:
            if (auto* window = qobject_cast<QWidget*>(object); window && window->isWindow() &&
                (window->isModal() || window->windowType() == Qt::Popup))
                reset_focus();
            break;
        default: break;
        }
        return false;
    }

public:
    bool connected() const { return gamepad_.connected(); }
    void race_input(bool active) {
        race_input_ = active;
        reset_focus();
    }

    GamepadNavigation() : QObject(qApp) {
        // Consume held edges and hotplug even while a child has the display.
        // Never replay pending presses when the selector becomes active again.
        qApp->installEventFilter(this);
        connect(qApp, &QGuiApplication::focusWindowChanged, this, &GamepadNavigation::reset_focus);
        connect(qApp, &QGuiApplication::applicationStateChanged, this, &GamepadNavigation::reset_focus);
        connect(qApp, &QApplication::focusChanged, this, [this] {
            if (!moving_focus_) reset_focus();
        });
        connect(&timer_, &QTimer::timeout, this, [this] { poll(true); });
        timer_.start(16);
    }
};
QPointer<GamepadNavigation> navigation;
} // namespace

void install_gamepad_navigation() {
    navigation = new GamepadNavigation;
}

void set_race_input_active(bool active) {
    if (navigation) navigation->race_input(active);
}

bool gamepad_connected() {
    return navigation && navigation->connected();
}
} // namespace boarder
