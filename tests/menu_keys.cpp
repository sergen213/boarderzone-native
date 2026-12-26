#include "menu_keys.hpp"
#include <array>
#include <iostream>
#include <stdexcept>

int main() try {
    std::array<QRectF, 4> controls{{
        {100, 100, 40, 20}, {}, {195, 100, 24, 20}, {150, 100, 180, 20}
    }};
    const auto move = [&](int dx, int dy) {
        return boarder::menu_neighbor(0, dx, dy, int(controls.size()), [&](int i) { return controls[i]; });
    };
    if (move(1, 0) != 3) throw std::logic_error("Skipped a wide button whose near edge was closest");
    if (move(-1, 0) != 0) throw std::logic_error("Wrapped past the leftmost button");

    controls[3] = {151, 220, 20, 20};
    controls[2] = {100, 100, 34, 20};
    if (move(1, 0) != 0) throw std::logic_error("Focused an overlapping or off-axis control");
    controls[1] = {125, 100, 20, 20};
    if (move(1, 0) != 1) throw std::logic_error("Rejected a partially overlapping button with a reachable edge");

    controls[1] = {};
    controls[2] = {100, 160, 40, 20};
    controls[3] = controls[2];
    if (move(0, 1) != 2) throw std::logic_error("Changed page order for equally close targets");
    if (move(0, -1) != 0) throw std::logic_error("Moved down on an Up press");
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
