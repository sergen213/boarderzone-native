#include "ride_menu.hpp"
#include "menu_art.hpp"
#include <QGuiApplication>
#include <QTemporaryDir>
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

namespace {
using namespace boarder;

void require(bool valid, const char* message) {
    if (!valid) throw std::runtime_error(message);
}

struct VideoSession {
    VideoSession() { if (!SDL_Init(SDL_INIT_VIDEO)) throw std::runtime_error(SDL_GetError()); }
    ~VideoSession() { SDL_Quit(); }
};

constexpr glm::ivec2 menu_size(1024, 768);
constexpr int render_size = 128;

void texture_row_updates(render::IRenderer& renderer) {
    constexpr auto side = 8u;
    using Image = std::array<std::uint8_t, side * side * 4>;
    const auto paint = [](Image& image, unsigned first, unsigned count, std::uint8_t red) {
        for (auto y = first; y < first + count; ++y) {
            for (unsigned x = 0; x < side; ++x) {
                const auto offset = (y * side + x) * 4;
                image[offset] = red;
                image[offset + 1] = std::uint8_t(x * 31);
                image[offset + 2] = std::uint8_t(y * 31);
                image[offset + 3] = 255;
            }
        }
    };
    const auto make_texture = [&](const Image& image, bool streaming, bool mips) {
        const auto texture = renderer.createTexture({
            .width = side, .height = side, .filter = mips ? render::Filter::Trilinear : render::Filter::Linear,
            .wrapU = render::Wrap::Clamp, .wrapV = render::Wrap::Clamp, .generateMips = mips,
            .pixels = image, .debugName = "Row update comparison", .streaming = streaming,
        });
        require(texture != 0, "Cannot create texture row update fixture");
        return texture;
    };
    const auto capture = [&](render::TextureHandle texture, float sprite_size) {
        require(renderer.beginFrame({0, 0, 0, 1}), "Cannot begin texture row update frame");
        renderer.setCanvas(glm::vec2(render_size), {0, 0, render_size, render_size});
        renderer.sprite({.texture = texture, .size = glm::vec2(sprite_size)});
        renderer.endFrame(render::FrameSync::complete);
        std::vector<std::uint8_t> pixels;
        int width = 0, height = 0;
        require(renderer.readback(pixels, width, height) && width == render_size && height == render_size,
                "Cannot read texture row update frame");
        require(pixels[(width + 1) * 4] != 0, "Texture row update sprite was not visible");
        return pixels;
    };
    const auto compare_fresh = [&](const std::vector<std::uint8_t>& actual, const Image& image,
                                   float sprite_size, bool mips, const char* failure) {
        const auto fresh = make_texture(image, false, mips);
        const auto expected = capture(fresh, sprite_size);
        renderer.destroyTexture(fresh);
        require(actual == expected, failure);
    };

    Image initial{};
    paint(initial, 0, side, 40);
    auto image = initial;
    const auto stream = make_texture(image, true, false);
    compare_fresh(capture(stream, 32), image, 32, false, "Initial streaming texture differs from a fresh texture");
    const auto change = [&](unsigned first, unsigned count, std::uint8_t red) {
        paint(image, first, count, red);
        renderer.updateTextureRows(stream, image, first, count);
    };
    const auto before = renderer.profile().textureUploadBytes;
    // Disjoint writes with an untouched gap, then overwrite a previously queued row.
    change(1, 2, 95);
    change(4, 2, 155);
    change(4, 1, 230);
    const auto middle = capture(stream, 32);
    const auto uploaded = renderer.profile().textureUploadBytes - before;
    require(uploaded >= 4 * side * 4 && uploaded < image.size(),
            "Coalesced streaming writes did not transfer a partial image");
    compare_fresh(middle, image, 32, false, "Coalesced middle rows differ from a fresh texture");

    change(0, 1, 100);
    change(side - 1, 1, 180);
    const auto edges = capture(stream, 32);
    compare_fresh(edges, image, 32, false, "Updated edge rows differ from a fresh texture");

    const auto before_invalid = renderer.profile().textureUploadBytes;
    renderer.updateTextureRows(stream, initial, 0, 0);
    renderer.updateTextureRows(stream, initial, side, 1);
    renderer.updateTextureRows(stream, initial, side - 1, 2);
    renderer.updateTextureRows(stream, initial, 2, std::numeric_limits<std::uint32_t>::max());
    renderer.updateTextureRows(stream, std::span(initial).first(initial.size() - 1), 0, 1);
    require(capture(stream, 32) == edges && renderer.profile().textureUploadBytes == before_invalid,
            "Invalid texture row updates changed the image or uploaded bytes");
    renderer.destroyTexture(stream);

    const auto mipmapped = make_texture(initial, false, true);
    image = initial;
    paint(image, 2, 2, 200);
    renderer.updateTextureRows(mipmapped, image, 2, 2);
    // Minify by two so the changed rows must be present in mip level one.
    compare_fresh(capture(mipmapped, 4), image, 4, true, "Texture row update left mip levels stale");
    renderer.destroyTexture(mipmapped);
}

std::string_view key_edge(RideMenu& menu, SDL_EventType type, SDL_Keycode key, bool repeat = false) {
    SDL_Event event{};
    event.key.type = type;
    event.key.key = key;
    event.key.repeat = repeat;
    if (key == SDLK_ESCAPE) event.key.scancode = SDL_SCANCODE_ESCAPE;
    if (key == SDLK_BACKSPACE) event.key.scancode = SDL_SCANCODE_BACKSPACE;
    return menu.input(event, menu_size, menu_size);
}

std::string_view press_key(RideMenu& menu, SDL_Keycode key) {
    const auto action = key_edge(menu, SDL_EVENT_KEY_DOWN, key);
    key_edge(menu, SDL_EVENT_KEY_UP, key);
    return action;
}

struct Pointer {
    RideMenu& menu;
    Uint8 button = SDL_BUTTON_LEFT;
    glm::ivec2 window_size = menu_size;
    glm::ivec2 drawable_size = menu_size;

    std::string_view edge(SDL_EventType type, glm::vec2 point) const {
        SDL_Event event{};
        event.button.type = type;
        event.button.button = button;
        event.button.x = point.x;
        event.button.y = point.y;
        return menu.input(event, window_size, drawable_size);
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
        menu.input(event, window_size, drawable_size);
    }
    void window(SDL_EventType type) const {
        SDL_Event event{};
        event.type = type;
        menu.input(event, window_size, drawable_size);
    }
};

// Normal HX mesh maxima in both stock editions, in menu coordinates.
constexpr glm::vec2 item_end(399.465912f, 51.578659f);
constexpr glm::vec2 small_end(185.358902f, 51.405739f);

void pointer_pages(RideMenu& menu) {
    const Pointer pointer{menu};
    constexpr glm::vec2 live_continue(420, 240), quit(440, 480), confirm_end = glm::vec2(375, 400) + small_end;
    constexpr glm::vec2 ghost_end = glm::vec2(375, 384) + small_end;
    menu.open({.terminal = true});
    require(pointer.click(glm::vec2(307.2f, 265.6f) + item_end) == "ID_CONTINUE" && !menu.visible(),
            "Finish command did not accept its exact bottom-right mesh edge");

    menu.open();
    require(pointer.click(quit).empty() && menu.command_visible(), "Pointer Quit bypassed confirmation");
    require(pointer.click(live_continue).empty() && menu.command_visible(), "Confirmation let a click reach the command page");
    pointer.down(confirm_end);
    pointer.window(SDL_EVENT_WINDOW_FOCUS_LOST);
    require(pointer.up(confirm_end).empty() && menu.command_visible(), "Focus loss did not disarm the prompt");
    require(pointer.click(confirm_end) == "ID_IN_GAME_QUIT_GAME" && !menu.visible(),
            "Confirmation did not accept its exact bottom-right mesh edge");

    menu.open();
    pointer.down(live_continue);
    menu.offer_ghost();
    require(pointer.up(ghost_end).empty() && !menu.command_visible() && menu.visible(),
            "Entering the ghost prompt transferred an armed press");
    require(pointer.click(ghost_end) == "ID_YES" && !menu.visible(), "Ghost prompt rejected its mesh edge");

    menu.offer_ghost();
    pointer.down(ghost_end);
    menu.open({.terminal = true});
    require(pointer.up(quit).empty() && menu.command_visible(), "Opening the finish page retained the ghost press");
    require(pointer.click(quit) == "ID_IN_GAME_QUIT_GAME" && !menu.visible(),
            "Finish Quit did not replace ghost prompt input");
}

void high_dpi_finish_pointer(RideMenu& menu) {
    const Pointer classic{.menu = menu, .window_size = {800, 600}, .drawable_size = {1200, 900}};
    menu.open({.replaying = true});
    require(classic.click({500, 247.78515625f}) == "ID_CONTINUE" && !menu.visible(),
            "A logical click inside Continue missed at 4:3");

    // At 150%, the odd width rounds up while height stays exactly 1.5x.
    // The click maps to y=386.502, before the mesh ends at 386.561.
    // Using the width ratio for Y instead maps to y=386.618 and misses.
    const Pointer wide{.menu = menu, .window_size = {1109, 624}, .drawable_size = {1664, 936}};
    menu.open({.replaying = true});
    require(wide.click({100, 257.66796875f}).empty() && menu.visible(),
            "A click in the wide side bar activated a finish command");
    require(wide.click({500, 257.66796875f}) == "ID_CONTINUE" && !menu.visible(),
            "A logical click inside Continue missed on a fractionally scaled wide window");
}

void fitted_finish_pointer(RideMenu& menu) {
    // The Continue mesh begins at (307.2, 265.6) on the original finish page.
    // Check near its top and left rather than at the center, where a missed
    // half-margin or a stretched page can still look clickable.
    for (const auto drawable : {glm::ivec2{900, 720}, {960, 720}, {1152, 720}, {1280, 720},
                                {1680, 720}, {2560, 720}, {1379, 811}}) {
        const glm::ivec2 window((drawable * 2 + 1) / 3);
        const Pointer pointer{.menu = menu, .window_size = window, .drawable_size = drawable};
        const float scale = std::min(drawable.x / 1024.f, drawable.y / 768.f);
        const glm::vec2 margin = (glm::vec2(drawable) - glm::vec2(menu_size) * scale) * .5f;
        const auto logical = [&](glm::vec2 point) {
            return (margin + point * scale) / glm::vec2(drawable) * glm::vec2(window);
        };
        menu.open({.replaying = true});
        require(pointer.click(logical({304, 280})).empty() && menu.visible(),
                "A click left of the fitted Continue button activated it");
        require(pointer.click(logical({500, 262})).empty() && menu.visible(),
                "A click above the fitted Continue button activated it");
        require(pointer.click(logical({310, 268})) == "ID_CONTINUE" && !menu.visible(),
                "The fitted Continue button missed a click inside its corner");
    }
}

void confirmations(RideMenu& menu) {
    const auto press = [&](SDL_Keycode key) { return press_key(menu, key); };
    constexpr std::string_view quit = "ID_IN_GAME_QUIT_GAME";
    const auto open_quit = [&] {
        menu.open();
        // With Restart and music disabled, Quit follows Continue in the Arcade menu.
        press(SDLK_TAB);
        require(press(SDLK_RETURN).empty() && menu.visible(), "Quit bypassed the confirmation");
    };

    constexpr RideMenuState runout{.terminal = true, .running_out = true};
    for (const auto state : {RideMenuState{}, runout}) {
        for (const auto key : {SDLK_LCTRL, SDLK_RCTRL, SDLK_F3})
            require(!menu.open_for_shortcut(key, state, false) && !menu.visible(),
                    "Control or F3 opened a live command page");
        for (const auto back : {SDLK_ESCAPE, SDLK_BACKSPACE}) {
            const auto other = back == SDLK_ESCAPE ? SDLK_BACKSPACE : SDLK_ESCAPE;
            require(menu.open_for_shortcut(back, state, false) && menu.command_visible(),
                    "Back did not pause a live ride or finish runout");
            require(key_edge(menu, SDL_EVENT_KEY_DOWN, back, true).empty() &&
                    key_edge(menu, SDL_EVENT_KEY_DOWN, other).empty() && menu.visible(),
                    "Held opening key allowed Back to resume before release");
            require(key_edge(menu, SDL_EVENT_KEY_UP, back).empty() && menu.visible(),
                    "Opening key release resumed the ride");
            key_edge(menu, SDL_EVENT_KEY_UP, other);
            press(SDLK_TAB);
            require(press(SDLK_RETURN).empty() && menu.visible(), "Paused Quit bypassed confirmation");
            require(key_edge(menu, SDL_EVENT_KEY_DOWN, back).empty() && menu.visible(),
                    "Fresh Back failed to decline Quit");
            require(key_edge(menu, SDL_EVENT_KEY_DOWN, back, true).empty() && menu.visible(),
                    "Held Back resumed the ride after declining Quit");
            key_edge(menu, SDL_EVENT_KEY_UP, back);
            require(press(other) == "ID_CONTINUE" && !menu.visible(), "Fresh Back did not resume after No");
        }
    }

    // A synthetic pause command has no corresponding keyboard release.
    menu.open();
    require(press(SDLK_ESCAPE) == "ID_CONTINUE" && !menu.visible(), "Synthetic pause left Back disarmed");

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
    press(SDLK_RIGHT);
    require(press(SDLK_SPACE).empty() && menu.command_visible(), "Right did not select No in the quit dialog");
    require(press(SDLK_RETURN).empty() && menu.command_visible(), "Declining quit lost the underlying selection");
    press(SDLK_RIGHT);
    press(SDLK_LEFT);
    require(press(SDLK_LCTRL) == quit && !menu.visible(), "Left did not return to Yes in the quit dialog");
    // Without Restart, the first authored command is Return to Menu, below Continue.
    menu.open({.replaying = true});
    press(SDLK_UP);
    require(press(SDLK_RETURN) == "ID_CONTINUE" && !menu.visible(), "Up skipped Continue on the replay page");
    open_quit();
    press(SDLK_TAB);
    require(press(SDLK_RETURN).empty() && menu.visible(), "Selecting No did not decline the pending quit");
    menu.offer_ghost();
    press(SDLK_TAB);
    require(press(SDLK_RETURN) == "ID_NO" && !menu.visible(), "Selecting No did not decline the ghost");
    menu.offer_ghost();
    require(press(SDLK_RETURN) == "ID_YES" && !menu.visible(), "Selecting Yes did not approve the ghost");

    open_quit();
    require(key_edge(menu, SDL_EVENT_KEY_DOWN, SDLK_ESCAPE).empty() && menu.visible(),
            "Escape did not dismiss only the confirmation");
    require(key_edge(menu, SDL_EVENT_KEY_DOWN, SDLK_BACKSPACE).empty() && menu.visible(),
            "A second back key press bypassed the shared release latch");
    require(key_edge(menu, SDL_EVENT_KEY_UP, SDLK_BACKSPACE).empty() && menu.visible(),
            "Releasing the back key continued the ride");
    require(key_edge(menu, SDL_EVENT_KEY_DOWN, SDLK_ESCAPE, true).empty() && menu.visible(),
            "A repeated Escape press continued the ride");
    require(key_edge(menu, SDL_EVENT_KEY_UP, SDLK_ESCAPE).empty() && menu.visible(),
            "Releasing Escape continued the ride");
    require(press(SDLK_BACKSPACE) == "ID_CONTINUE" && !menu.visible(),
            "A fresh back press did not continue the ride after release");

    open_quit();
    key_edge(menu, SDL_EVENT_KEY_DOWN, SDLK_ESCAPE);
    SDL_Event lost{};
    lost.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    require(menu.input(lost, menu_size, menu_size).empty() && menu.visible(), "Focus loss resumed the ride");
    require(press(SDLK_BACKSPACE) == "ID_CONTINUE" && !menu.visible(),
            "A missed key release during focus loss left Back disabled");

    open_quit();
    key_edge(menu, SDL_EVENT_KEY_DOWN, SDLK_ESCAPE);
    press(SDLK_RETURN);
    SDL_Event controller_back{};
    controller_back.type = SDL_EVENT_KEY_DOWN;
    controller_back.key.key = SDLK_ESCAPE;
    require(menu.input(controller_back, menu_size, menu_size).empty() && menu.visible(),
            "Controller Back did not dismiss the prompt while the physical latch was closed");
    require(menu.input(controller_back, menu_size, menu_size) == "ID_CONTINUE" && !menu.visible(),
            "A second controller Back required a nonexistent key release");
}

void arcade_music_commands(const CourseSource& source) {
    constexpr glm::vec2 previous(402, 385), next(600, 385);
    for (const bool has_music : {false, true}) {
        RideMenu menu(source, "ARCADE", true, has_music, false);
        const Pointer pointer{menu};
        menu.open({.replaying = true});
        press_key(menu, SDLK_DOWN);
        require(press_key(menu, SDLK_RETURN) == "ID_CONTINUE" && !menu.visible(),
                "Down from Restart skipped Continue on the replay page");
        for (const bool replaying : {false, true}) {
            const glm::vec2 resume(420, replaying ? 290 : 240);
            for (const auto& [point, music_command] : {
                     std::pair{previous, "ID_IN_GAME_PREV_MUSIC"}, std::pair{next, "ID_IN_GAME_NEXT_MUSIC"}}) {
                menu.open({.replaying = replaying}, false);
                pointer.move(resume);
                pointer.move(point);
                const auto choice = press_key(menu, SDLK_RETURN);
                if (has_music) {
                    require(choice == music_command && menu.visible(),
                            "Hover did not select the available song command without leaving the menu");
                    require(press_key(menu, SDLK_ESCAPE) == "ID_CONTINUE" && !menu.visible(),
                            "Back did not choose Continue after a song command");
                } else {
                    require(choice == "ID_CONTINUE" && !menu.visible(),
                            "A hidden song command took focus away from Continue");
                }
            }
        }
    }
}

void network_commands(const CourseSource& source) {
    RideMenu menu(source, "NETWORK", false, true, false);
    const auto press = [&](SDL_Keycode key) { return press_key(menu, key); };
    SDL_Event lost{};
    lost.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    menu.input(lost, menu_size, menu_size);
    require(!menu.command_visible(), "Focus loss opened a network command page");

    menu.open();
    require(menu.command_visible(), "Live network commands did not open");
    menu.input(lost, menu_size, menu_size);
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

    menu.open();
    press(SDLK_TAB);
    press(SDLK_TAB);
    require(press(SDLK_RETURN) == "ID_IN_GAME_RETURN_PLAYER_TO_TRACK" && !menu.command_visible(),
            "Recovery did not close the live command page");

    menu.open({.terminal = true});
    require(menu.command_visible(), "Finish network commands did not open");
    // Finish commands put Next Music immediately after Continue.
    press(SDLK_TAB);
    require(press(SDLK_RETURN) == "ID_IN_GAME_NEXT_MUSIC" && menu.command_visible(), "Music closed the finish command page");
    require(press(SDLK_ESCAPE) == "ID_CONTINUE" && !menu.command_visible(), "Finish command page did not close");

    const Pointer pointer{menu};
    menu.open({.terminal = true});
    require(pointer.click({350, 385}) == "ID_IN_GAME_PREV_MUSIC" && menu.command_visible(),
            "Overlapping stock Quit blocked the finish page's music pointer command");
    require(pointer.click({350, 285}) == "ID_QUIT_NETWORK_GAME" && !menu.command_visible(),
            "The relocated network finish Quit was not clickable");
}

void replay_pause_shortcuts(const CourseSource& source) {
    RideMenu menu(source, "PRACTISE", true, false, false);
    constexpr RideMenuState replay{.replaying = true};
    require(!menu.open_for_shortcut(SDLK_F3, replay, false) && !menu.visible(), "F3 opened a replay menu");
    for (const auto key : {SDLK_LCTRL, SDLK_RCTRL, SDLK_BACKSPACE, SDLK_ESCAPE}) {
        require(menu.open_for_shortcut(key, replay, false) && menu.command_visible(),
                "A replay shortcut did not open the finish command page");
        require(key_edge(menu, SDL_EVENT_KEY_DOWN, key, true).empty() &&
                key_edge(menu, SDL_EVENT_KEY_UP, key).empty() && menu.command_visible(),
                "A repeat or release of the opening key continued playback");
        require(press_key(menu, SDLK_BACKSPACE) == "ID_CONTINUE" && !menu.visible(),
                "A fresh Backspace did not continue playback after opening the finish page");
    }
}

void career_commands(const CourseSource& source) {
    constexpr RideMenuState runout{.terminal = true, .running_out = true};
    constexpr RideMenuState replay{.replaying = true, .terminal = true};
    require(!replay.continue_starts_replay(), "Continue rewound the replay of a frozen result");
    struct EventPage {
        std::string_view prefix, accept, abandon;
        int abandon_tab;
    };
    for (const auto& event : {EventPage{"CHAMPIONSHIP_QUALIFICATION", "ID_IN_GAME_QUALIFICATION_RACE",
                                      "ID_IN_GAME_SKIP_QUALIFICATION", 2},
                             EventPage{"CHAMPIONSHIP", "ID_IN_GAME_NEXT_RACE", "ID_IN_GAME_RETIRE_RACE", 1},
                             EventPage{"OEE", "ID_IN_GAME_NEXT_EXHIBITION", "ID_IN_GAME_RETIRE_RACE", 1}}) {
        RideMenu menu(source, event.prefix, false, false, false);
        const auto press = [&](SDL_Keycode key) { return press_key(menu, key); };

        menu.open(runout);
        require(press(SDLK_RETURN) == "ID_CONTINUE" && !menu.visible() && !runout.continue_starts_replay(),
                "Closing a runout menu accepted the result or skipped the ride-out");

        menu.open(runout);
        for (int i = 0; i < event.abandon_tab; ++i) press(SDLK_TAB);
        require(press(SDLK_RETURN).empty() && menu.visible(), "A live exit bypassed confirmation before replay");
        require(press(SDLK_ESCAPE).empty() && menu.visible(), "Declining the live exit closed the runout menu");
        require(press(SDLK_RETURN).empty() && menu.visible(), "Declining the live exit lost its focus");
        require(press(SDLK_RETURN) == event.abandon && !menu.visible(), "Confirming the live exit chose the wrong action");

        menu.open(replay);
        require(press(SDLK_ESCAPE) == "ID_CONTINUE" && !menu.visible() && !replay.continue_starts_replay(),
                "Continuing an active replay replaced that replay");
        menu.open(replay);
        require(press(SDLK_RETURN) == event.accept && !menu.visible(), "Replay did not enable its authored accept action");

        for (const auto key : {SDLK_LCTRL, SDLK_RCTRL}) {
            require(menu.open_for_shortcut(key, replay, false), "Control did not open the replay command page");
            require(key_edge(menu, SDL_EVENT_KEY_UP, key).empty() && menu.visible(),
                    "Releasing the opening Control advanced the series");
            require(key_edge(menu, SDL_EVENT_KEY_DOWN, key) == event.accept && !menu.visible(),
                    "Pressing Control in the replay command page did not advance the series");
        }
    }

    RideMenu practice(source, "PRACTISE", true, false, false);
    practice.open(runout);
    press_key(practice, SDLK_TAB);
    require(key_edge(practice, SDL_EVENT_KEY_UP, SDLK_SPACE).empty() && practice.visible(),
            "Releasing Space activated the focused Practice Restart");
    require(key_edge(practice, SDL_EVENT_KEY_DOWN, SDLK_SPACE) == "ID_IN_GAME_RESTART" && !practice.visible(),
            "Pressing Space did not activate the focused Practice Restart");
    practice.open(replay);
    require(press_key(practice, SDLK_RETURN) == "ID_IN_GAME_RESTART" && !practice.visible(),
            "Practice did not allow another run from the replay menu");
    practice.open(replay, false);
    require(press_key(practice, SDLK_RETURN) == "ID_CONTINUE" && !practice.visible(),
            "Disabled Practice Restart was still focused from replay");
}

void pointer_priority(const fs::path& root, const fs::path& overlay, render::IRenderer& renderer) {
    constexpr glm::vec2 overlap(160, 200), tie(160, 465);
    constexpr glm::vec2 right(590, 330);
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
        button("ID_IN_GAME_QUIT_GAME", right, 0);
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

    // UIT 1000f220 reverses the bottom-edge penalty on Left. The lower
    // group wins even though the upper group's centre is five units nearer.
    for (const bool restart : {true, false}) {
        menu.open({}, restart);
        pointer.move(right + item_end * .5f);
        press_key(menu, SDLK_LEFT);
        require(press_key(menu, SDLK_RETURN) == (restart ? "ID_IN_GAME_RESTART" : "ID_IN_GAME_NEXT_MUSIC"),
                "Left chose the wrong edge or focused a disabled Restart");
    }

    menu.open();
    require(pointer.click(center) == "ID_CONTINUE", "Press ignored the active button under the pointer");
    menu.open();
    pointer.move(center);
    require(pointer.click(center) == "ID_IN_GAME_RETURN_PLAYER_TO_TRACK", "Overlap did not focus the lowest depth");
    menu.open();
    require(pointer.click(tie_center) == "ID_IN_GAME_RESTART", "Equal depths did not retain the first button");
    menu.open({}, false);
    require(pointer.click(tie_center) == "ID_IN_GAME_NEXT_MUSIC", "Hidden Restart blocked the visible button");

    for (const auto point : {bottom_right,
                            glm::vec2(std::nextafter(bottom_right.x, 0.f), bottom_right.y),
                            glm::vec2(bottom_right.x, std::nextafter(bottom_right.y, 0.f))}) {
        menu.open();
        require(pointer.click(point) == "ID_CONTINUE", "Closed mesh boundary rejected an inside click");
    }
    for (const auto point : {glm::vec2(std::nextafter(bottom_right.x, 1024.f), bottom_right.y),
                            glm::vec2(bottom_right.x, std::nextafter(bottom_right.y, 768.f))}) {
        menu.open();
        require(pointer.click(point).empty() && menu.visible(), "Accepted a point beyond the mesh boundary");
        require(press_key(menu, SDLK_RETURN).empty() && menu.visible(), "Empty press left an active button");
    }
    menu.open();
    pointer.down(bottom_right);
    require(pointer.up(bottom_right + glm::vec2(1.f)) == "ID_CONTINUE", "Lowered button did not move its hit box");

    menu.open();
    pointer.down(center);
    require(pointer.up(tie_center).empty() && menu.visible(), "Release transferred the press to a different command");
    require(press_key(menu, SDLK_RETURN) == "ID_CONTINUE", "Release without motion changed focus");

    for (const auto button : {Uint8{SDL_BUTTON_RIGHT}, Uint8{SDL_BUTTON_MIDDLE}}) {
        const Pointer secondary{menu, button};
        menu.open();
        require(secondary.click(tie_center).empty() && menu.visible(), "A secondary button selected a command");
        require(press_key(menu, SDLK_RETURN) == "ID_CONTINUE", "A secondary button changed focus");
        menu.open();
        pointer.down(center);
        require(secondary.click(tie_center).empty() && menu.visible(), "A secondary release completed the primary press");
        require(pointer.up(center) == "ID_CONTINUE" && !menu.visible(), "A secondary button disarmed the primary press");
    }

    menu.open();
    pointer.move(center);
    pointer.down(center);
    pointer.move(outside);
    pointer.move(center);
    require(pointer.up(center) == "ID_IN_GAME_RETURN_PLAYER_TO_TRACK", "Drag out and back did not rearm the same button");

    menu.open();
    pointer.move(center);
    pointer.down(center);
    pointer.move(tie_center);
    pointer.move(center);
    require(pointer.up(center).empty() && menu.visible(), "Focus transfer did not cancel the original press");

    menu.open();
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
    const bool vulkan = argc == 3 && std::string_view(argv[2]) == "--vulkan";
    if (argc != 2 && !vulkan) throw std::runtime_error("Pass an original installation or archive [--vulkan]");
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
    const auto backend = vulkan ? render::Backend::Vulkan : render::Backend::OpenGL;
    render::InitOptions options;
    options.vsync = false;
    render::prepareWindowHints(backend, options);
    const std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> window(
        SDL_CreateWindow("Ride menu test", render_size, render_size,
                         render::requiredWindowFlags(backend) | SDL_WINDOW_HIDDEN),
        SDL_DestroyWindow);
    if (!window) throw std::runtime_error(SDL_GetError());
    std::string error;
    const auto renderer = render::createRenderer(backend, window.get(), options, error);
    if (!renderer) throw std::runtime_error(error);

    texture_row_updates(*renderer);

    TextureLibrary textures(game, *renderer);
    const HeightField grid{};
    const CourseSource source{game, grid, {}, {}, {}, {}, textures, *renderer};
    RideMenu menu(source, "ARCADE", false, false, true);
    confirmations(menu);
    pointer_pages(menu);
    high_dpi_finish_pointer(menu);
    fitted_finish_pointer(menu);
    arcade_music_commands(source);
    network_commands(source);
    career_commands(source);
    replay_pause_shortcuts(source);
    pointer_priority(root, fs::path(temporary.path().toStdString()) / "pointer-priority", *renderer);
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
