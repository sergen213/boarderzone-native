#include "menu_surface.hpp"
#include "ride_device.hpp"
#include <QApplication>
#include <QWidget>
#include <SDL3/SDL.h>
#include <sys/socket.h>
#include <xcb/xtest.h>
#include <array>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>

namespace {
void require(bool valid, const char* message) {
    if (!valid) throw std::runtime_error(message);
}

template<class T>
auto reply(T* value) {
    require(value, "X11 request failed");
    return std::unique_ptr<T, decltype(&std::free)>(value, std::free);
}

struct VideoSession {
    ~VideoSession() { SDL_Quit(); }
};

void check_mouse(xcb_connection_t* x) {
    QWidget menu;
    menu.setGeometry(80, 60, 640, 480);
    menu.show();
    QApplication::sync();

    // Destroy the SDL wrapper before its Qt child, then shut down SDL.
    VideoSession video;
    boarder::MenuSurface surface(menu);
    surface.prepare_video();
    if (!SDL_Init(SDL_INIT_VIDEO)) throw std::runtime_error(SDL_GetError());
    std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> window(
        surface.create_window("Menu click test", 640, 480, 0), SDL_DestroyWindow);
    if (!window) throw std::runtime_error(SDL_GetError());
    const auto child = static_cast<xcb_window_t>(SDL_GetNumberProperty(
        SDL_GetWindowProperties(window.get()), SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0));
    require(child != XCB_NONE, "Missing SDL child XID");
    const auto root = xcb_setup_roots_iterator(xcb_get_setup(x)).data->root;
    constexpr std::array<xcb_point_t, 2> points{{{93, 112}, {407, 283}}};
    std::size_t received = 0;
    std::optional<boarder::RideMouse> ride;
    auto pump = [&] {
        surface.pump();
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (!surface.translate_input(event)) continue;
            if (ride) {
                ride->enqueue(event);
                continue;
            }
            if (event.type != SDL_EVENT_MOUSE_BUTTON_DOWN && event.type != SDL_EVENT_MOUSE_BUTTON_UP) continue;
            require(received < points.size() * 2, "Extra SDL button event");
            const auto point = points[received / 2];
            const auto expected = received % 2 ? SDL_EVENT_MOUSE_BUTTON_UP : SDL_EVENT_MOUSE_BUTTON_DOWN;
            require(event.type == expected && event.button.button == SDL_BUTTON_LEFT,
                    "Wrong SDL button or down/up order");
            require(event.button.x == point.x && event.button.y == point.y, "Wrong child click coordinates");
            ++received;
        }
    };

    const auto deadline = SDL_GetTicks() + 3000;
    for (;;) {
        pump();
        const auto attributes = reply(xcb_get_window_attributes_reply(x, xcb_get_window_attributes(x, child), nullptr));
        if (attributes->map_state == XCB_MAP_STATE_VIEWABLE) break;
        require(SDL_GetTicks() < deadline, "SDL child never became viewable");
        SDL_Delay(5);
    }
    auto inject = [&](uint8_t type, uint8_t detail, int16_t px, int16_t py) {
        const auto request = xcb_test_fake_input_checked(x, type, detail, XCB_CURRENT_TIME, root, px, py, 0);
        if (auto* error = xcb_request_check(x, request)) {
            std::free(error);
            throw std::runtime_error("XTEST input failed");
        }
        // Give both event loops a turn with the button held, not just after release.
        const auto until = SDL_GetTicks() + 50;
        do {
            pump();
            SDL_Delay(2);
        } while (SDL_GetTicks() < until);
    };
    for (auto point : points) {
        const auto pos = reply(xcb_translate_coordinates_reply(x,
            xcb_translate_coordinates(x, child, root, point.x, point.y), nullptr));
        inject(XCB_MOTION_NOTIFY, 0, pos->dst_x, pos->dst_y);
        inject(XCB_BUTTON_PRESS, XCB_BUTTON_INDEX_1, 0, 0);
        inject(XCB_BUTTON_RELEASE, XCB_BUTTON_INDEX_1, 0, 0);
    }
    pump();
    require(received == points.size() * 2, "Missing SDL click: expected two complete down/up pairs");

    // Xvfb has no window manager to focus the game child for relative mode.
    xcb_set_input_focus(x, XCB_INPUT_FOCUS_PARENT, child, XCB_CURRENT_TIME);
    xcb_flush(x);
    auto* input = surface.input_window();
    const auto focus_deadline = SDL_GetTicks() + 3000;
    while (SDL_GetKeyboardFocus() != input) {
        require(SDL_GetTicks() < focus_deadline, "SDL child never received keyboard focus");
        pump();
        SDL_Delay(2);
    }
    ride.emplace(input);
    ride->capture(true);
    require(SDL_GetWindowRelativeMouseMode(input), "Ride did not engage relative mouse mode");
    auto sample = [&] { return ride->actions_at(SDL_GetTicksNS()); };
    const boarder::RideActions initial{.mouse = boarder::MouseAxes{0, 0}};
    require(sample() == initial, "Menu motion leaked into capture");

    // XTEST detail 1 sends a relative delta. Queue it before sampling the
    // preceding deadline: XI raw timestamps and SDL ticks have different epochs.
    const auto before = SDL_GetTicksNS();
    inject(XCB_MOTION_NOTIFY, 1, 37, 19);
    require(ride->actions_at(before) == initial, "Relative motion arrived before its deadline");
    const boarder::RideActions moved{.mouse = boarder::MouseAxes{37, 19}};
    require(sample() == moved, "Relative motion missing or counted twice at ride deadline");
    require(sample() == moved, "Relative motion repeated on the next tick");

    inject(XCB_BUTTON_PRESS, XCB_BUTTON_INDEX_1, 0, 0);
    require(sample() == boarder::RideActions{.jump = true, .mouse = boarder::MouseAxes{}},
            "Captured click did not jump and recenter");
    inject(XCB_BUTTON_RELEASE, XCB_BUTTON_INDEX_1, 0, 0);
    const boarder::RideActions centered{.mouse = boarder::MouseAxes{}};
    require(sample() == centered, "Captured release did not end jump");

    ride->capture(false);
    pump();
    ride->capture(true);
    const auto resumed = SDL_GetTicksNS();
    inject(XCB_MOTION_NOTIFY, 1, -23, 11);
    require(ride->actions_at(resumed) == centered, "Resume lost center or consumed future motion");
    const boarder::RideActions turned{.mouse = boarder::MouseAxes{489, 523}};
    require(sample() == turned, "Resumed relative motion missing or counted twice");
    pump();
    require(sample() == turned, "Resumed delta repeated on an idle tick");
    ride->capture(false);
}
} // namespace

int main(int argc, char** argv) try {
    const int server = qEnvironmentVariableIntValue("BOARDERZONE_PRIVATE_X11_PID");
    require(server > 0, "Run only through mesa-display.sh --input-only");
    std::unique_ptr<xcb_connection_t, decltype(&xcb_disconnect)> x(xcb_connect(nullptr, nullptr), xcb_disconnect);
    require(!xcb_connection_has_error(x.get()), "Cannot connect to private X11 server");
    // A stale environment marker must never authorize input on a different display.
    ucred peer{};
    socklen_t size = sizeof(peer);
    require(getsockopt(xcb_get_file_descriptor(x.get()), SOL_SOCKET, SO_PEERCRED, &peer, &size) == 0 &&
            peer.pid == server, "XTEST connection is not to the private Xvfb process");
    QApplication app(argc, argv);
    check_mouse(x.get());
    return 0;
} catch (const std::exception& error) {
    std::cerr << "menu_surface: " << error.what() << '\n';
    return 1;
}
