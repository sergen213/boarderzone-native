#include "ride_menu.hpp"
#include "menu_art.hpp"
#include <QGuiApplication>
#include <QTemporaryDir>
#include <SDL3/SDL.h>
#include <cmath>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>

namespace {
using namespace boarder;

void require(bool valid, const char* message) {
    if (!valid) throw std::runtime_error(message);
}

struct VideoSession {
    VideoSession() { if (!SDL_Init(SDL_INIT_VIDEO)) throw std::runtime_error(SDL_GetError()); }
    ~VideoSession() { SDL_Quit(); }
};

std::string_view press_key(RideMenu& menu, SDL_Keycode key) {
    SDL_Event event{};
    event.key.type = SDL_EVENT_KEY_DOWN;
    event.key.key = key;
    return menu.input(event, 1024, 768);
}

struct Pointer {
    RideMenu& menu;

    std::string_view edge(SDL_EventType type, glm::vec2 point) const {
        SDL_Event event{};
        event.button.type = type;
        event.button.button = SDL_BUTTON_LEFT;
        event.button.x = point.x;
        event.button.y = point.y;
        return menu.input(event, 1024, 768);
    }
    void down(glm::vec2 point) const {
        require(edge(SDL_EVENT_MOUSE_BUTTON_DOWN, point).empty(), "Pointer press activated before release");
    }
    std::string_view up(glm::vec2 point) const {
        return edge(SDL_EVENT_MOUSE_BUTTON_UP, point);
    }
    std::string_view click(glm::vec2 point) const {
        down(point);
        return up(point);
    }
    void move(glm::vec2 point) const {
        SDL_Event event{};
        event.motion.type = SDL_EVENT_MOUSE_MOTION;
        event.motion.x = point.x;
        event.motion.y = point.y;
        menu.input(event, 1024, 768);
    }
    void window(SDL_EventType type) const {
        SDL_Event event{};
        event.type = type;
        menu.input(event, 1024, 768);
    }
};

// Normal HX mesh maxima in both stock editions, in menu coordinates.
constexpr glm::vec2 item_end(399.465912f, 51.578659f);
constexpr glm::vec2 small_end(185.358902f, 51.405739f);

void pointer_pages(RideMenu& menu) {
    const Pointer pointer{menu};
    constexpr glm::vec2 live_continue(420, 240), quit(440, 480), confirm_end = glm::vec2(375, 400) + small_end;
    constexpr glm::vec2 ghost_end = glm::vec2(375, 384) + small_end;
    menu.open(true);
    require(pointer.click(glm::vec2(307.2f, 265.6f) + item_end) == "ID_CONTINUE" && !menu.visible(),
            "Finish command did not accept its exact bottom-right mesh edge");

    menu.open(false);
    require(pointer.click(quit).empty() && menu.command_visible(), "Pointer Quit bypassed confirmation");
    require(pointer.click(live_continue).empty() && menu.command_visible(), "Confirmation let a click reach the command page");
    pointer.down(confirm_end);
    pointer.window(SDL_EVENT_WINDOW_FOCUS_LOST);
    require(pointer.up(confirm_end).empty() && menu.command_visible(), "Focus loss did not disarm the prompt");
    require(pointer.click(confirm_end) == "ID_IN_GAME_QUIT_GAME" && !menu.visible(),
            "Confirmation did not accept its exact bottom-right mesh edge");

    menu.open(false);
    pointer.down(live_continue);
    menu.offer_ghost();
    require(pointer.up(ghost_end).empty() && !menu.command_visible() && menu.visible(),
            "Entering the ghost prompt transferred an armed press");
    require(pointer.click(ghost_end) == "ID_YES" && !menu.visible(), "Ghost prompt rejected its mesh edge");

    menu.offer_ghost();
    pointer.down(ghost_end);
    menu.open(true);
    require(pointer.up(quit).empty() && menu.command_visible(), "Opening the finish page retained the ghost press");
    require(pointer.click(quit) == "ID_IN_GAME_QUIT_GAME" && !menu.visible(),
            "Finish Quit did not replace ghost prompt input");
}

void confirmations(RideMenu& menu) {
    const auto press = [&](SDL_Keycode key) { return press_key(menu, key); };
    constexpr std::string_view quit = "ID_IN_GAME_QUIT_GAME";
    const auto open_quit = [&] {
        menu.open(false);
        // With Restart and music disabled, Quit follows Continue in the Arcade menu.
        press(SDLK_TAB);
        require(press(SDLK_RETURN).empty() && menu.visible(), "Quit bypassed the confirmation");
    };

    for (const auto back : {SDLK_ESCAPE, SDLK_BACKSPACE}) {
        open_quit();
        require(press(back).empty() && menu.visible(), "Back did not decline the pending quit");
        require(press(SDLK_RETURN).empty() && menu.visible(), "Back did not restore focus to Quit");
        require(press(SDLK_RETURN) == quit && !menu.visible(), "Yes did not resume the pending quit");

        menu.offer_ghost();
        require(menu.visible() && !menu.command_visible(), "Ghost dialog counted as a command page");
        require(press(back) == "ID_NO" && !menu.visible(), "Back did not decline the ghost and close its prompt");
    }

    open_quit();
    press(SDLK_TAB);
    require(press(SDLK_RETURN).empty() && menu.visible(), "Selecting No did not decline the pending quit");
    menu.offer_ghost();
    press(SDLK_TAB);
    require(press(SDLK_RETURN) == "ID_NO" && !menu.visible(), "Selecting No did not decline the ghost");
    menu.offer_ghost();
    require(press(SDLK_RETURN) == "ID_YES" && !menu.visible(), "Selecting Yes did not approve the ghost");

    menu.open(false);
    require(press(SDLK_BACKSPACE).empty() && menu.visible(), "Prompt Backspace escaped the ordinary pause menu");
}

void network_commands(const CourseSource& source) {
    RideMenu menu(source, "NETWORK", false, true, false);
    const auto press = [&](SDL_Keycode key) { return press_key(menu, key); };
    SDL_Event lost{};
    lost.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    menu.input(lost, 1024, 768);
    require(!menu.command_visible(), "Focus loss opened a network command page");

    menu.open(false);
    require(menu.command_visible(), "Live network commands did not open");
    menu.input(lost, 1024, 768);
    require(menu.command_visible(), "Focus loss closed the live network commands");
    // Live commands are Continue, Quit, Recover, Next Music, Prev Music.
    press(SDLK_TAB);
    require(press(SDLK_RETURN).empty() && menu.command_visible(), "Quit confirmation hid the live command page");
    require(press(SDLK_ESCAPE).empty() && menu.command_visible(), "Canceling quit closed the live command page");
    press(SDLK_TAB);
    press(SDLK_TAB);
    require(press(SDLK_RETURN) == "ID_IN_GAME_NEXT_MUSIC" && menu.command_visible(), "Music closed the live command page");
    press(SDLK_ESCAPE);
    require(!menu.command_visible(), "Escape did not close the live command page");

    menu.open(false);
    press(SDLK_TAB);
    press(SDLK_TAB);
    require(press(SDLK_RETURN) == "ID_IN_GAME_RETURN_PLAYER_TO_TRACK" && !menu.command_visible(),
            "Recovery did not close the live command page");

    menu.open(true);
    require(menu.command_visible(), "Finish network commands did not open");
    // Finish commands put Next Music immediately after Continue.
    press(SDLK_TAB);
    require(press(SDLK_RETURN) == "ID_IN_GAME_NEXT_MUSIC" && menu.command_visible(), "Music closed the finish command page");
    require(press(SDLK_ESCAPE) == "ID_CONTINUE" && !menu.command_visible(), "Finish command page did not close");

    const Pointer pointer{menu};
    menu.open(true);
    require(pointer.click({350, 385}) == "ID_IN_GAME_PREV_MUSIC" && menu.command_visible(),
            "Overlapping stock Quit blocked the finish page's music pointer command");
    require(pointer.click({350, 285}) == "ID_QUIT_NETWORK_GAME" && !menu.command_visible(),
            "The relocated network finish Quit was not clickable");
}

void pointer_priority(const fs::path& root, const fs::path& overlay, render::IRenderer& renderer) {
    constexpr glm::vec2 overlap(160, 200), tie(160, 465);
    const auto file = overlay / "supreme/main_menu/main_menu/id_arcade_in_game_menu.txt";
    fs::create_directories(file.parent_path());
    {
        std::ofstream page(file);
        page << R"(Main_Menu_Page {
Main_Menu_Page {
name = "ID_ARCADE_IN_GAME_MENU";
location = {0,0,0};
background_template = "";
title_id = "";
subtitle_id = "";
};
Null_Render {
{{0,0,0},{0,0,0},{X,Y,-}}};
};
)";
        const auto button = [&](std::string_view action, glm::vec2 point, int depth) {
            page << "Menu_Button {\nMenu_Button {\nname = \"" << action << "\";\n"
                 << "location = {" << point.x << ',' << point.y << ',' << depth << "};\n"
                 << "};\nSr_Mesh_Plane_Render {\nname = \"Item_Button\";\n};\n};\n";
        };
        button("ID_CONTINUE", overlap, 6);
        button("ID_IN_GAME_RETURN_PLAYER_TO_TRACK", overlap, -2);
        button("ID_IN_GAME_PREV_MUSIC", overlap, 3);
        button("ID_IN_GAME_RESTART", tie, -4);
        button("ID_IN_GAME_NEXT_MUSIC", tie, -4);
        page.close();
        require(bool(page), "Cannot write the pointer priority fixture");
    }

    const Installation game(root, {overlay});
    TextureLibrary textures(game, renderer);
    const HeightField grid{};
    const CourseSource source{game, grid, {}, {}, {}, {}, textures, renderer};
    RideMenu menu(source, "ARCADE", true, true, false);

    const Pointer pointer{menu};
    constexpr auto center = overlap + item_end * .5f;
    constexpr auto tie_center = tie + item_end * .5f;
    constexpr auto bottom_right = overlap + item_end;
    constexpr glm::vec2 outside(20, 20);

    menu.open(false);
    require(pointer.click(center) == "ID_CONTINUE", "Press ignored the active button under the pointer");
    menu.open(false);
    pointer.move(center);
    require(pointer.click(center) == "ID_IN_GAME_RETURN_PLAYER_TO_TRACK", "Overlap did not focus the lowest depth");
    menu.open(false);
    require(pointer.click(tie_center) == "ID_IN_GAME_RESTART", "Equal depths did not retain the first button");
    menu.open(false, false);
    require(pointer.click(tie_center) == "ID_IN_GAME_NEXT_MUSIC", "Hidden Restart blocked the visible button");

    for (const auto point : {bottom_right,
                            glm::vec2(std::nextafter(bottom_right.x, 0.f), bottom_right.y),
                            glm::vec2(bottom_right.x, std::nextafter(bottom_right.y, 0.f))}) {
        menu.open(false);
        require(pointer.click(point) == "ID_CONTINUE", "Closed mesh boundary rejected an inside click");
    }
    for (const auto point : {glm::vec2(std::nextafter(bottom_right.x, 1024.f), bottom_right.y),
                            glm::vec2(bottom_right.x, std::nextafter(bottom_right.y, 768.f))}) {
        menu.open(false);
        require(pointer.click(point).empty() && menu.visible(), "Accepted a point beyond the mesh boundary");
        require(press_key(menu, SDLK_RETURN).empty() && menu.visible(), "Empty press left an active button");
    }
    menu.open(false);
    pointer.down(bottom_right);
    require(pointer.up(bottom_right + glm::vec2(1.f)) == "ID_CONTINUE", "Lowered button did not move its hit box");

    menu.open(false);
    pointer.down(center);
    require(pointer.up(tie_center).empty() && menu.visible(), "Release transferred the press to a different command");
    require(press_key(menu, SDLK_RETURN) == "ID_CONTINUE", "Release without motion changed focus");

    menu.open(false);
    pointer.move(center);
    pointer.down(center);
    pointer.move(outside);
    pointer.move(center);
    require(pointer.up(center) == "ID_IN_GAME_RETURN_PLAYER_TO_TRACK", "Drag out and back did not rearm the same button");

    menu.open(false);
    pointer.move(center);
    pointer.down(center);
    pointer.move(tie_center);
    pointer.move(center);
    require(pointer.up(center).empty() && menu.visible(), "Focus transfer did not cancel the original press");

    menu.open(false);
    pointer.move(center);
    pointer.down(center);
    pointer.window(SDL_EVENT_WINDOW_MOUSE_LEAVE);
    require(pointer.up(center).empty() && menu.visible(), "Release after leaving the window still activated");
    pointer.down(center);
    pointer.window(SDL_EVENT_WINDOW_MOUSE_LEAVE);
    pointer.move(center);
    require(pointer.up(center) == "ID_IN_GAME_RETURN_PLAYER_TO_TRACK", "Reentry did not restore the held press");
}
} // namespace

int main(int argc, char** argv) try {
    QGuiApplication app(argc, argv);
    if (argc != 2) throw std::runtime_error("Pass an original installation or archive");
    QTemporaryDir temporary;
    require(temporary.isValid(), "Cannot create a private test directory");
    auto root = fs::canonical(argv[1]);
    if (!fs::is_directory(root)) {
        const auto archive = root;
        root = fs::path(temporary.path().toStdString()) / "game";
        import_game(archive, root, {});
    }
    const Installation game(root);

    VideoSession video;
    constexpr auto backend = render::Backend::OpenGL;
    render::InitOptions options;
    options.vsync = false;
    render::prepareWindowHints(backend, options);
    const std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> window(
        SDL_CreateWindow("Ride menu test", 128, 128, render::requiredWindowFlags(backend) | SDL_WINDOW_HIDDEN),
        SDL_DestroyWindow);
    if (!window) throw std::runtime_error(SDL_GetError());
    std::string error;
    const auto renderer = render::createRenderer(backend, window.get(), options, error);
    if (!renderer) throw std::runtime_error(error);

    TextureLibrary textures(game, *renderer);
    const HeightField grid{};
    const CourseSource source{game, grid, {}, {}, {}, {}, textures, *renderer};
    RideMenu menu(source, "ARCADE", false, false, true);
    confirmations(menu);
    pointer_pages(menu);
    network_commands(source);
    pointer_priority(root, fs::path(temporary.path().toStdString()) / "pointer-priority", *renderer);
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
