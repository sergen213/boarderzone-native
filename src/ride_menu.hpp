#pragma once

#include "world.hpp"
#include <SDL3/SDL_events.h>

namespace boarder {
struct RideMenuState {
    bool replaying = false;
    bool terminal = false;
    bool running_out = false;

    bool continue_starts_replay() const { return terminal && !running_out && !replaying; }
};

class RideMenu {
public:
    RideMenu(const CourseSource&, std::string_view prefix, bool allow_restart, bool has_music, bool can_save_ghost);
    void offer_ghost();
    void open(RideMenuState state = {}, bool can_restart = true);
    // Physical press only: Escape and Backspace need a release before Back can act again.
    bool open_for_shortcut(SDL_Keycode shortcut, RideMenuState state, bool can_restart);
    bool visible() const { return visible_; }
    bool command_visible() const { return visible_ && !saving_ghost_; }
    std::string_view input(const SDL_Event& event, glm::ivec2 window_size, glm::ivec2 drawable_size);
    void draw(render::IRenderer&, int width, int height, bool shared_pause) const;

private:
    struct Canvas;
    struct Picture {
        render::TextureHandle texture;
        glm::vec2 position, size;
    };
    struct Button {
        std::string action;
        Picture normal, focused;
        glm::vec2 hit_min, hit_max;
        float depth;
        bool enabled = true;
    };
    using Page = std::vector<Button>;
    struct Dialog {
        Page buttons;
        Picture panel{};
        int yes = 0, no = 0;
    };
    Page live_, finish_;
    Dialog confirmation_, ghost_;
    Picture pause_label_{};
    bool visible_ = false, finished_ = false, saving_ghost_ = false;
    bool back_released_ = true;
    int focus_ = -1, pending_ = -1;
    enum class Press { idle, inside, outside };
    Press press_ = Press::idle;

    const Page& page() const;
    glm::vec2 press_offset(int index) const;
    bool contains(int index, glm::vec2 point, const Canvas&) const;
    int hit(glm::vec2 point, const Canvas&) const;
    void focus(int index);
    void navigate(int dx, int dy);
    std::string_view activate();
};
} // namespace boarder
