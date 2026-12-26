#pragma once
#include "world.hpp"
#include "course_view.hpp"

namespace boarder {
nlohmann::json animate_rider(SDL_Window* window, render::IRenderer& renderer,
                             const Installation& game, const ViewOptions& options);
} // namespace boarder
