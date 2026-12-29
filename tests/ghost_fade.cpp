#include "course_view.hpp"
#include "ghost_fade.hpp"

#include <iostream>
#include <stdexcept>

namespace {
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void check_ghost_fade() {
    using namespace boarder;
    const auto lens = projection(1280, 720, original_vertical_fov);
    const glm::vec3 player(0, 0, -7), foreground(0, 0, -3);
    const GhostFade enhanced(player, lens, original_near_clip, original_far_clip);
    const float covered = enhanced.opacity_scale(foreground);
    require(covered > 0 && covered < .2f, "Foreground ghost did not fade to a visible trace");
    require(enhanced.opacity_scale({0, 0, -.2f}) <= covered, "Near-plane ghost obscures the player");

    const float crossing_near = enhanced.opacity_scale({1.6f, 0, -3});
    const float crossing_far = enhanced.opacity_scale({2.1f, 0, -3});
    require(covered < crossing_near && crossing_near < crossing_far && crossing_far < 1,
            "Opacity did not recover gradually across the rider's silhouette");
    require(enhanced.opacity_scale({4, 0, -3}) == 1 && enhanced.opacity_scale({0, 4, -3}) == 1,
            "Unobstructed foreground ghost was faded");

    const float at_player = enhanced.opacity_scale(player);
    const float partially_behind = enhanced.opacity_scale({0, 0, -8});
    require(at_player < partially_behind && partially_behind < 1,
            "Opacity did not recover gradually as the ghost crossed behind the player");
    require(enhanced.opacity_scale({0, 0, -12}) == 1 && enhanced.opacity_scale({0, 0, -330}) == 1 &&
            enhanced.opacity_scale({0, 0, 2}) == 1, "Ghost behind the rider or camera was faded");

    const GhostFade classic;
    require(classic.opacity_scale(foreground) == 1, "Classic changed the original foreground opacity");
    const GhostFade outside_view({30, 0, -7}, lens, original_near_clip, original_far_clip);
    require(outside_view.opacity_scale(foreground) == 1, "An off-screen player faded a ghost");
}
} // namespace

int main() {
    try { check_ghost_fade(); }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
