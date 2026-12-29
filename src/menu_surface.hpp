#pragma once
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_video.h>
#include <memory>

class QWidget;

namespace boarder {
class MenuMusic;
// The menu owns the top-level window for a race and its return screens.
// A course renderer borrows only the native child for its own lifetime.
class MenuSurface {
public:
    explicit MenuSurface(QWidget& menu);
    ~MenuSurface();
    static MenuSurface* active();
    void prepare_video();
    SDL_Window* create_window(const char* title, int width, int height, SDL_WindowFlags flags);
    void release_window();
    SDL_Window* input_window() const;
    void translate_input(SDL_Event& event) const;
    void release_video();
    void pump();
    // Borrow the same stream across championship celebrations and menu return.
    MenuMusic* music = nullptr;
private:
    struct Data;
    std::unique_ptr<Data> data_;
};
} // namespace boarder
