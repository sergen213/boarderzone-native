#pragma once
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_video.h>
#include <memory>

class QWidget;

namespace boarder {
class MenuMusic;
class ClubHandoff;
// The menu owns the top-level window for a race and its return screens.
// A course renderer borrows only the native child for its own lifetime.
class MenuSurface {
public:
    explicit MenuSurface(QWidget& menu);
    ~MenuSurface();
    static MenuSurface* active();
    static bool has_keyboard_focus(SDL_Window* window);
    // Register the Wayland input surface before the compositor first maps it.
    void prepare_menu();
    void prepare_video();
    SDL_Window* create_window(const char* title, int width, int height, SDL_WindowFlags flags);
    void release_window();
    SDL_Window* input_window() const;
    // Reject events queued for a previous drawable before handling shortcuts.
    [[nodiscard]] bool translate_input(SDL_Event& event) const;
    void release_video();
    void pump();
    // Inherit the menu's resource policy across solo and network launches.
    bool skip_art_pack = false;
    // Borrow the same stream across championship celebrations and menu return.
    MenuMusic* music = nullptr;
    // Borrowed only while launching a downhill ride from the open club.
    ClubHandoff* club_handoff = nullptr;
private:
    struct Data;
    std::unique_ptr<Data> data_;
};
} // namespace boarder
