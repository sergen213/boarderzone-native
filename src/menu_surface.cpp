#include "menu_surface.hpp"
#include "gamepad_navigation.hpp"

#include <QByteArray>
#include <QCoreApplication>
#include <QEvent>
#include <QGuiApplication>
#include <QPointer>
#include <QSurfaceFormat>
#include <QWidget>
#include <QWindow>
#include <qpa/qplatformnativeinterface.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_properties.h>
#include <xcb/xcb.h>
#include <xcb/xinput.h>
#include <cstdlib>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace boarder {
namespace {
MenuSurface* current_surface = nullptr;

// Two clients selecting button presses on the same child compete for X11's
// implicit pointer grab. SDL can see the press but never see the release.
// Leave Qt's parent and all non-button subscriptions alone.
void release_child_buttons(QWindow& child) {
#if QT_CONFIG(xcb)
    auto* x11 = qGuiApp->nativeInterface<QNativeInterface::QX11Application>();
    auto* connection = x11->connection();
    const auto window = xcb_window_t(child.winId());
    const auto attributes = xcb_get_window_attributes(connection, window);
    if (auto* reply = xcb_get_window_attributes_reply(connection, attributes, nullptr)) {
        constexpr auto buttons = XCB_EVENT_MASK_BUTTON_PRESS | XCB_EVENT_MASK_BUTTON_RELEASE;
        const uint32_t mask = reply->your_event_mask & ~buttons;
        if (mask != reply->your_event_mask)
            xcb_change_window_attributes(connection, window, XCB_CW_EVENT_MASK, &mask);
        std::free(reply);
    }

    const auto* extension = xcb_get_extension_data(connection, &xcb_input_id);
    if (!extension || !extension->present) return;
    const auto query = xcb_input_xi_get_selected_events(connection, window);
    if (auto* reply = xcb_input_xi_get_selected_events_reply(connection, query, nullptr)) {
        constexpr auto buttons = XCB_INPUT_XI_EVENT_MASK_BUTTON_PRESS | XCB_INPUT_XI_EVENT_MASK_BUTTON_RELEASE;
        for (auto it = xcb_input_xi_get_selected_events_masks_iterator(reply); it.rem; xcb_input_event_mask_next(&it)) {
            if (!it.data->mask_len) continue;
            auto& mask = *xcb_input_event_mask_mask(it.data);
            if (!(mask & buttons)) continue;
            mask &= ~buttons;
            xcb_input_xi_select_events(connection, window, 1, it.data);
        }
        std::free(reply);
    }
#else
    Q_UNUSED(child);
#endif
}

void* wayland_surface(QWindow& window) {
    return QGuiApplication::platformNativeInterface()->nativeResourceForWindow("surface", &window);
}

SDL_Window* wrap_window(std::string_view driver, QWindow& window, const char* title,
                        QSize size, SDL_WindowFlags flags, bool input_only = false) {
    const auto properties = SDL_CreateProperties();
    if (!properties) return nullptr;
    const bool initialized =
        SDL_SetNumberProperty(properties, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER, size.width()) &&
        SDL_SetNumberProperty(properties, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER, size.height()) &&
        SDL_SetNumberProperty(properties, SDL_PROP_WINDOW_CREATE_FLAGS_NUMBER, Sint64(flags)) &&
        SDL_SetStringProperty(properties, SDL_PROP_WINDOW_CREATE_TITLE_STRING, title) &&
        (!input_only || SDL_SetBooleanProperty(properties, SDL_PROP_WINDOW_CREATE_EXTERNAL_GRAPHICS_CONTEXT_BOOLEAN, true));
    bool attached = false;
    if (initialized && driver == "x11") {
        attached = SDL_SetNumberProperty(properties, SDL_PROP_WINDOW_CREATE_X11_WINDOW_NUMBER, Sint64(window.winId()));
    } else if (initialized) {
        if (auto* surface = wayland_surface(window))
            attached = SDL_SetPointerProperty(properties, SDL_PROP_WINDOW_CREATE_WAYLAND_WL_SURFACE_POINTER, surface);
        else
            SDL_SetError("Qt did not expose a native Wayland surface");
    }
    auto* wrapper = attached ? SDL_CreateWindowWithProperties(properties) : nullptr;
    SDL_DestroyProperties(properties);
    return wrapper;
}
} // namespace

struct MenuSurface::Data final : QObject {
    struct Presentation {
        QRect geometry;
        QString title;
        QPointer<QWidget> focus;
    };

    explicit Data(QWidget& host) : menu(host) {
        menu.installEventFilter(this);
        connect(qGuiApp, &QGuiApplication::focusWindowChanged, this, [this](QWindow* window) {
            if (!wayland_input || !saved) return;
            const bool focused = window && window == menu.windowHandle();
            if (focused == root_focused) return;
            set_root_focus(focused);
            // SDL may have missed the initial enter as well as the matching
            // leave. Clear its snapshot before any later resynchronization.
            if (!focused) SDL_ResetKeyboard();
            SDL_Event event{};
            event.type = focused ? SDL_EVENT_WINDOW_FOCUS_GAINED : SDL_EVENT_WINDOW_FOCUS_LOST;
            event.window.windowID = SDL_GetWindowID(wayland_input);
            SDL_PushEvent(&event);
        });
    }

    QWidget& menu;
    std::string_view driver;
    std::unique_ptr<QWindow> child;
    SDL_Window* render = nullptr;
    SDL_Window* wayland_input = nullptr;
    std::optional<Presentation> saved;
    QByteArray render_title;
    QSize input_size, render_size;
    QPoint content_origin;
    bool focus_pending = false;
    bool root_focused = false;
    std::optional<QtGamepadFocus> pad_focus;
    bool close_pending = false;
    bool installed_driver = false;
    bool changed_display = false;
    void* old_display = nullptr;

    bool is_wayland() const { return driver == "wayland"; }

    SDL_Window* input() const { return is_wayland() ? wayland_input : render; }

    void set_root_focus(bool focused) {
        root_focused = focused;
        if (!focused) pad_focus.reset();
        else if (!pad_focus) pad_focus.emplace();
    }

    bool eventFilter(QObject*, QEvent* event) override {
        if (!saved) return false;
        switch (event->type()) {
        case QEvent::WindowActivate:
            focus_pending = !is_wayland();
            break;
        case QEvent::Close:
            close_pending = true;
            event->ignore();
            return true;
        case QEvent::ShortcutOverride:
            event->accept();
            return true;
        case QEvent::KeyPress:
        case QEvent::KeyRelease:
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonRelease:
        case QEvent::MouseButtonDblClick:
        case QEvent::MouseMove:
        case QEvent::Wheel:
            // The native SDL connection also receives these. Delivering them
            // to the Qt menu would re-enter it while the race is running.
            return true;
        default: break;
        }
        return false;
    }

    void place_child() {
        content_origin = {};
        if (is_wayland()) {
            // Qt positions the child in client coordinates, while SDL sees
            // pointer events relative to the entire input wl_surface.
            const auto margins = menu.windowHandle()->frameMargins();
            content_origin = {margins.left(), margins.top()};
        }
        const auto area = menu.rect();
        if (child->geometry() != area) child->setGeometry(area);
    }

    QSize pixel_size() const { return child->size() * child->devicePixelRatio(); }

    void focus_child() {
#if QT_CONFIG(xcb)
        if (auto* x11 = qGuiApp->nativeInterface<QNativeInterface::QX11Application>()) {
            auto* connection = x11->connection();
            // The child is not a window-manager toplevel. Focus it directly,
            // but never take focus from another application.
            xcb_set_input_focus(connection, XCB_INPUT_FOCUS_PARENT, xcb_window_t(child->winId()), XCB_CURRENT_TIME);
            xcb_flush(connection);
        }
#endif
    }
};

MenuSurface::MenuSurface(QWidget& menu) : data_(std::make_unique<Data>(menu)) {
    if (current_surface) throw std::logic_error("A menu race surface is already active");
    current_surface = this;
}

MenuSurface::~MenuSurface() {
    const bool owns_video = data_->wayland_input != nullptr;
    if (owns_video) {
        set_menu_input_window(nullptr);
        data_->set_root_focus(false);
        SDL_DestroyWindow(std::exchange(data_->wayland_input, nullptr));
    }
    release_video();
    if (owns_video) SDL_QuitSubSystem(SDL_INIT_VIDEO);
    current_surface = nullptr;
}

MenuSurface* MenuSurface::active() { return current_surface; }

bool MenuSurface::has_keyboard_focus(SDL_Window* window) {
    // Wayland can deliver wl_keyboard.enter before SDL knows the already
    // mapped Qt surface. Its key events then arrive with window ID zero.
    if (current_surface && current_surface->data_->wayland_input == window)
        return current_surface->data_->root_focused;
    return SDL_GetKeyboardFocus() == window;
}

void MenuSurface::prepare_menu() {
    if (!QGuiApplication::platformName().startsWith(QStringLiteral("wayland"))) return;
    // SDL ignores wl_pointer.enter and wl_keyboard.enter for unregistered
    // surfaces. Register the root before its first frame, then keep it and
    // its video reference while the Club changes courses beneath it.
    prepare_video();
    auto& data = *data_;
    data.menu.winId();
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) throw std::runtime_error(SDL_GetError());
    data.input_size = data.menu.size();
    data.wayland_input = wrap_window(data.driver, *data.menu.windowHandle(), "Game menus", data.input_size, 0, true);
    if (!data.wayland_input) {
        const std::runtime_error error(SDL_GetError());
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        throw error;
    }
    set_menu_input_window(data.wayland_input);
}

void MenuSurface::prepare_video() {
    auto& data = *data_;
    if (data.wayland_input) return;
    const auto platform = QGuiApplication::platformName();
    if (platform == QStringLiteral("xcb")) data.driver = "x11";
    else if (platform.startsWith(QStringLiteral("wayland"))) data.driver = "wayland";
    else throw std::runtime_error("The in-menu course needs Qt's X11 or Wayland platform");

    const auto* configured = SDL_GetHint(SDL_HINT_VIDEO_DRIVER);
    if (configured && data.driver != configured)
        throw std::runtime_error("Qt and SDL must use the same window system for an in-menu course");

    if (data.is_wayland()) {
        // This must be set before SDL initializes video; wl_surface objects
        // are meaningful only on the Wayland connection that created them.
        const auto properties = SDL_GetGlobalProperties();
        auto* display = QGuiApplication::platformNativeInterface()->nativeResourceForIntegration("display");
        if (!display) throw std::runtime_error("Qt did not expose its Wayland connection");
        data.old_display = SDL_GetPointerProperty(properties, SDL_PROP_GLOBAL_VIDEO_WAYLAND_WL_DISPLAY_POINTER, nullptr);
        if (data.old_display != display) {
            if (SDL_WasInit(SDL_INIT_VIDEO))
                throw std::runtime_error("SDL video is already running on a different Wayland connection");
            if (!SDL_SetPointerProperty(properties, SDL_PROP_GLOBAL_VIDEO_WAYLAND_WL_DISPLAY_POINTER, display))
                throw std::runtime_error(SDL_GetError());
            data.changed_display = true;
        }
    }
    if (!configured) {
        if (!SDL_SetHint(SDL_HINT_VIDEO_DRIVER, data.driver.data())) {
            release_video();
            throw std::runtime_error("Could not select SDL's matching video driver");
        }
        data.installed_driver = true;
    }
}

SDL_Window* MenuSurface::create_window(const char* title, int width, int height, SDL_WindowFlags flags) {
    auto& data = *data_;
    const auto* driver = SDL_GetCurrentVideoDriver();
    if (!driver || driver != data.driver) {
        SDL_SetError("Qt and SDL opened different window systems");
        return nullptr;
    }
    auto* parent = data.menu.windowHandle();
    if (!parent) {
        SDL_SetError("The in-game menu does not have a native window");
        return nullptr;
    }

    if (!data.saved) {
        if (data.is_wayland()) {
            // Do not feed the Qt launch gesture to the new course.
            SDL_PumpEvents();
            SDL_FlushEvents(SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_UP);
            SDL_FlushEvents(SDL_EVENT_MOUSE_MOTION, SDL_EVENT_MOUSE_WHEEL);
            data.set_root_focus(QGuiApplication::focusWindow() == parent);
        }
        auto* focus = data.menu.focusWidget();
        data.saved.emplace(Data::Presentation{data.menu.geometry(), data.menu.windowTitle(), focus});
        if (!data.menu.isMaximized() && !data.menu.isFullScreen()) {
            const auto size = QSize(width, height) / parent->devicePixelRatio();
            if (size != data.menu.size()) {
                QRect target(QPoint{}, size);
                target.moveCenter(data.menu.geometry().center());
                data.menu.setGeometry(target);
            }
        }
    }
    data.render_title = title;
    const auto caption = QString::fromUtf8(title);
    data.menu.setWindowTitle(caption);
    data.child = std::make_unique<QWindow>(parent);
    data.child->setTitle(caption);
    if (data.is_wayland()) {
        data.child->setFlag(Qt::WindowTransparentForInput);
        // Qt owns the buffer scale/viewport for its subsurface; SDL must
        // not create a second fractional-scale or viewport object for it.
        flags &= ~SDL_WINDOW_HIGH_PIXEL_DENSITY;
    } else if (flags & SDL_WINDOW_OPENGL) {
        // Select a GL-capable X11 visual before the child is created. SDL
        // subsequently creates its own context against that drawable.
        QSurfaceFormat format;
        format.setVersion(4, 5);
        format.setProfile(QSurfaceFormat::CoreProfile);
        format.setSwapBehavior(QSurfaceFormat::DoubleBuffer);
        format.setAlphaBufferSize(0);
        format.setDepthBufferSize(0);
        format.setStencilBufferSize(0);
        format.setSamples(0);
        data.child->setFormat(format);
        data.child->setSurfaceType(QSurface::OpenGLSurface);
    }
    if (data.is_wayland()) {
        // The subsurface gets its role on show, but remains unmapped until
        // its first graphics buffer is presented.
        data.child->show();
        data.place_child();
    } else {
        // Set up the X11 drawable without obscuring the loading screen;
        // the first interactive pump maps the child.
        data.place_child();
        data.child->create();
        release_child_buttons(*data.child);
        QGuiApplication::sync();
    }
    data.render_size = data.pixel_size();
    data.render = wrap_window(data.driver, *data.child, title, data.render_size, flags | SDL_WINDOW_HIDDEN);
    data.focus_pending = data.render && !data.is_wayland();
    return data.render;
}

SDL_Window* MenuSurface::input_window() const { return data_->input(); }

void MenuSurface::release_window() {
    // Display destroys the SDL renderer and wrapper before their Qt surface.
    data_->render = nullptr;
    data_->child.reset();
    data_->focus_pending = false;
}

void MenuSurface::release_video() {
    auto& data = *data_;
    release_window();
    if (data.wayland_input) {
        // A close request or an exception can leave the ride without opening
        // its pause menu. The Qt menu must not inherit the game's pointer lock.
        if (SDL_GetWindowRelativeMouseMode(data.wayland_input))
            SDL_SetWindowRelativeMouseMode(data.wayland_input, false);
        data.set_root_focus(false);
    }
    if (!data.wayland_input && data.changed_display) {
        const auto properties = SDL_GetGlobalProperties();
        if (data.old_display)
            SDL_SetPointerProperty(properties, SDL_PROP_GLOBAL_VIDEO_WAYLAND_WL_DISPLAY_POINTER, data.old_display);
        else
            SDL_ClearProperty(properties, SDL_PROP_GLOBAL_VIDEO_WAYLAND_WL_DISPLAY_POINTER);
        data.changed_display = false;
    }
    if (!data.wayland_input && data.installed_driver) {
        SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
        data.installed_driver = false;
    }
    data.close_pending = false;
    if (data.saved) {
        auto presentation = std::move(*data.saved);
        data.saved.reset();
        if (!data.menu.isMaximized() && !data.menu.isFullScreen() && data.menu.geometry() != presentation.geometry)
            data.menu.setGeometry(presentation.geometry);
        data.menu.setWindowTitle(presentation.title);
        if (presentation.focus) presentation.focus->setFocus(Qt::OtherFocusReason);
    }
}

void MenuSurface::pump() {
    auto& data = *data_;
    QCoreApplication::processEvents();
    if (!data.render) return;
    data.place_child();
    if (data.is_wayland()) {
        if (const auto size = data.menu.size(); size != data.input_size && size.isValid()) {
            if (SDL_SetWindowSize(data.wayland_input, size.width(), size.height())) data.input_size = size;
        }
        if (const auto size = data.pixel_size(); size != data.render_size && size.isValid()) {
            if (SDL_SetWindowSize(data.render, size.width(), size.height())) data.render_size = size;
        }
    } else {
        if (!data.child->isVisible()) {
            data.child->show();
            QGuiApplication::sync();
        }
        if (data.focus_pending && data.menu.isActiveWindow()) {
            data.focus_child();
            data.focus_pending = false;
        }
    }
    if (const auto* title = SDL_GetWindowTitle(data.render); title && *title && data.render_title != title) {
        data.render_title = title;
        data.menu.setWindowTitle(QString::fromUtf8(title));
    }
    if (data.close_pending) {
        SDL_Event event{};
        event.type = SDL_EVENT_WINDOW_CLOSE_REQUESTED;
        event.window.windowID = SDL_GetWindowID(data.input());
        if (SDL_PushEvent(&event)) data.close_pending = false;
    }
}

bool MenuSurface::translate_input(SDL_Event& event) const {
    const auto& data = *data_;
    // The X11 child receives input directly. On Wayland its transparent
    // subsurface leaves both keyboard and pointer with the Qt toplevel.
    switch (event.type) {
    case SDL_EVENT_JOYSTICK_AXIS_MOTION:
    case SDL_EVENT_JOYSTICK_BALL_MOTION:
    case SDL_EVENT_JOYSTICK_HAT_MOTION:
    case SDL_EVENT_JOYSTICK_BUTTON_DOWN:
    case SDL_EVENT_JOYSTICK_BUTTON_UP:
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
        // Keep device changes flowing even when queued controls are stale.
        return !data.wayland_input || data.root_focused;
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
        if (data.wayland_input && !data.root_focused) return false;
        return !event.key.windowID || event.key.windowID == SDL_GetWindowID(data.input());
    case SDL_EVENT_MOUSE_MOTION:
        if (event.motion.windowID != SDL_GetWindowID(data.input())) return false;
        event.motion.x -= float(data.content_origin.x());
        event.motion.y -= float(data.content_origin.y());
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
        if (event.button.windowID != SDL_GetWindowID(data.input())) return false;
        event.button.x -= float(data.content_origin.x());
        event.button.y -= float(data.content_origin.y());
        break;
    case SDL_EVENT_MOUSE_WHEEL:
        return event.wheel.windowID == SDL_GetWindowID(data.input());
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
    case SDL_EVENT_WINDOW_FOCUS_LOST:
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
        return event.window.windowID == SDL_GetWindowID(data.input());
    default: break;
    }
    return true;
}
} // namespace boarder
