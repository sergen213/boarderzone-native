#include "lamp_grid.hpp"

#include <algorithm>
#include <array>
#include <iostream>
#include <stdexcept>

namespace {
using boarder::LampGrid;
using Lamp = LampGrid::Lamp;

void expect(const LampGrid& grid, float x, float z, std::initializer_list<unsigned> ids) {
    if (!std::ranges::equal(grid.at(x, z), ids)) throw std::runtime_error("Wrong lamp list at " +
        std::to_string(x) + "," + std::to_string(z));
}

void grid_edges() {
    expect({}, 0, 0, {});
    const LampGrid grid(std::array{Lamp{1,1,1}, Lamp{12,1,1}, Lamp{20,1,1}, Lamp{1,31,1}});
    // The first boundary rounds to cell zero. The second rounds to two.
    // The lamp straddling x=20 belongs to both the second and third cell.
    expect(grid, 10, 1, {0});
    expect(grid, 10.1f, 1, {1,2});
    expect(grid, 19, 1, {1,2});
    expect(grid, 20, 1, {2});
    expect(grid, 21, 1, {2});
    expect(grid, 21.1f, 1, {});
    expect(grid, 1, -1, {});
    expect(grid, 1, 15, {});
    expect(grid, 1, 25, {3}); // The lamp starts at the shared Z edge.
    expect(grid, 1, 32, {3});
    expect(grid, 1, 32.01f, {});
    expect(grid, 2.01f, 31, {});
}

void zero_range() {
    const Lamp point{10, 1, 0};
    expect(LampGrid(std::array{point}), 10, 1, {});
    expect(LampGrid(std::array{point, Lamp{20, 1, 0}}), 10, 1, {});
    const LampGrid mixed(std::array{Lamp{1, 1, 1}, point, Lamp{12, 1, 1}});
    expect(mixed, 10, 1, {0, 1});
    expect(mixed, 11, 1, {1, 2});
}

void rounded_last_cell() {
    // 10 - 2^-20 is representable, but adding 10 rounds up to 20.
    // The last lamp touches the extra cell starting at that rounded edge.
    constexpr float first = 1.f - 0x1p-20f;
    const LampGrid grid(std::array{Lamp{first,first,1}, Lamp{19,first,1}, Lamp{first,19,1}});
    expect(grid, 20, 1, {1});
    expect(grid, 1, 20, {2});
}

void trimmed() {
    // Global x starts at -10. The lower row's first kept cell is [20,30]
    // but x lookup starts at the left edge of its first lamp, 26.
    const LampGrid grid(std::array{Lamp{45,25,1}, Lamp{-9,1,1}, Lamp{27,25,1}, Lamp{31,25,1}, Lamp{45,25,1}});
    expect(grid, -10, 0, {1});
    expect(grid, 25, 25, {});
    expect(grid, 27, 25, {2,3});
    expect(grid, 35, 25, {2,3});
    expect(grid, 37, 25, {3});
    expect(grid, 46, 25, {0,4});
    expect(grid, 47, 25, {});
}

void oversized() {
    for (const auto lamp : {Lamp{0,0,50000}, Lamp{1e20f,0,1}, Lamp{0,0,1e9f}}) {
        try { LampGrid grid(std::array{lamp}); }
        catch (const std::runtime_error&) { continue; }
        throw std::runtime_error("Excessive lamp grid accepted");
    }
}
} // namespace

int main() {
    try { grid_edges(); zero_range(); rounded_last_cell(); trimmed(); oversized(); }
    catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
