#include "ride_menu.hpp"
#include "menu_art.hpp"
#include <QGuiApplication>
#include <QTemporaryDir>
#include <SDL3/SDL.h>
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
}

void pointer_priority(const fs::path& root, const fs::path& overlay, render::IRenderer& renderer) {
    const QPointF overlap(160, 200), tie(160, 465);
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
        const auto button = [&](std::string_view action, QPointF point, int depth) {
            page << "Menu_Button {\nMenu_Button {\nname = \"" << action << "\";\n"
                 << "location = {" << point.x() << ',' << point.y() << ',' << depth << "};\n"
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

    MenuSprites sprites;
    load_menu_sprites(sprites, game, "item_button");
    const auto inside = sprites.at("item_button").bounds({})
                            .intersected(sprites.at("item_button_focus").bounds({}));
    require(!inside.isEmpty(), "Button states have no common hit point");
    const auto click = [&](QPointF anchor) {
        const auto point = anchor + inside.center();
        SDL_Event event{};
        event.button.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
        event.button.button = SDL_BUTTON_LEFT;
        event.button.x = float(point.x());
        event.button.y = float(point.y());
        menu.input(event, 1024, 768);
        event.button.type = SDL_EVENT_MOUSE_BUTTON_UP;
        return menu.input(event, 1024, 768);
    };

    menu.open(false);
    require(click(overlap) == "ID_IN_GAME_RETURN_PLAYER_TO_TRACK", "Overlap did not select the lowest depth");
    menu.open(false);
    require(click(tie) == "ID_IN_GAME_RESTART", "Equal depths did not retain the first button");
    menu.open(false, false);
    require(click(tie) == "ID_IN_GAME_NEXT_MUSIC", "Hidden Restart blocked the visible button");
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
    network_commands(source);
    pointer_priority(root, fs::path(temporary.path().toStdString()) / "pointer-priority", *renderer);
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
