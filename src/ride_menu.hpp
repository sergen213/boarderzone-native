#pragma once

#include "world.hpp"
#include <SDL3/SDL_events.h>

namespace boarder {
class RideMenu {
public:
    RideMenu(const CourseSource&, std::string_view prefix, bool allow_restart, bool has_music, bool can_save_ghost);
    void offer_ghost();
    void open(bool finish, bool can_restart = true);
    bool visible() const { return visible_; }
    bool command_visible() const { return visible_ && !saving_ghost_; }
    std::string_view input(const SDL_Event& event, int width, int height);
    void draw(render::IRenderer&, int width, int height, bool shared_pause) const;

private:
    struct Picture {
        render::TextureHandle texture;
        glm::vec2 position, size;
    };
    struct Button {
        std::string action;
        Picture normal, focused;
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
    int focus_ = 0, pressed_ = -1, pending_ = -1;

    const Page& page() const;
    int hit(float x, float y, int width, int height) const;
    void navigate(glm::vec2 direction);
    std::string_view activate();
};
} // namespace boarder
