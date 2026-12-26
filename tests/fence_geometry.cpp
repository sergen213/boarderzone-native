#include "fence_layout.hpp"
#include "installation.hpp"

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;

void check(bool condition, const char* reason) {
    if (!condition) throw std::logic_error(reason);
}

void border_height() {
    HeightField terrain{32, 32, 1, std::vector<float>(32 * 32)};
    for (unsigned i = 0; i < 32; ++i) {
        terrain.heights[31 * 32 + i] = 12;
        terrain.heights[i * 32 + 31] = 12;
    }
    const auto along_x = parse_settings("fence", R"(
        control_points={{0,0,0},{6,0,0},{12,0,0},{18,0,0}};
        location_offset={0,1,8}; height=2;
    )");
    const auto along_z = parse_settings("fence", R"(
        control_points={{0,0,0},{0,0,6},{0,0,12},{0,0,18}};
        location_offset={8,1,0}; height=2;
    )");
    for (bool rigid : {false, true}) {
        for (bool horizontal : {false, true}) {
            FenceLayout layout(horizontal ? along_x : along_z, terrain);
            std::uint32_t random = 1;
            check(layout.place({0, 1, 0, rigid}, random), "Border panel did not advance");
            // At coordinate zero the two negative taps carry 5/6 of the
            // weight. Apply the world offset only after sampling the terrain.
            const auto edge = layout.transform({0, 1, 0});
            check(std::abs(edge.y - 13) < .00001f, "Fence lost the far-edge contribution before offset");
            const auto inner = layout.transform({1, 1, horizontal ? 3.f : -3.f});
            check(std::abs(inner.y - (rigid ? 13 : 3)) < .00001f,
                  "Only rigid panels should reuse the center height across their depth");
        }
    }
}

void random_dimensions() {
    const HeightField flat{32, 32, 1, std::vector<float>(32 * 32)};
    const auto placement = parse_settings("fence", R"(
        control_points={{0,0,0},{6,0,0},{12,0,0},{18,0,0}};
        width=8; height=4; depth=3;
        width_random_multiplier=8; height_random_multiplier=4; depth_random_multiplier=2;
    )");
    FenceLayout layout(placement, flat);
    std::uint32_t random = 1;
    check(layout.place({0, 1, 0, false}, random), "Random panel did not advance");
    const auto end = layout.transform({1, 1, 1});
    // Draws 41, 18467, 6334. The first width passes its target on the
    // 134th spline step (0.03 world units per step on this straight line).
    check(std::abs(end.x - 10.02f) < .0001f && end.y == 2 + 18467.f / 16384 &&
          std::abs(end.z - (2 + 6334.f / 32768)) < .001f,
          "Panel dimensions must consume width, height and depth draws in that order");
}
} // namespace

int main() try {
    border_height();
    random_dimensions();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
