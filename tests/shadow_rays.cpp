#include "shadow_bake.hpp"
#include "ride_surface.hpp"

#include <array>
#include <cmath>
#include <glm/geometric.hpp>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;

void border_controls() {
    const HeightField grid{3, 3, 1, {0, 0, 6, 0, 0, 6, 12, 12, 18}};
    // At the origin the two negative taps carry 5/6 of each axis.
    const auto contact = ride_surface_point(grid, 0, 0);
    const auto normal = ride_surface_normal(grid, 0, 0);
    if (std::abs(ride_surface_height(grid, 0, 0) - 15) > 1e-5 || std::abs(contact.height - 15) > 1e-5 ||
        glm::length(glm::vec3(contact.normal) - glm::normalize(glm::vec3(-3, -1, -6))) > 1e-5f ||
        glm::length(normal - glm::vec3(contact.normal)) > 1e-5f)
        throw std::runtime_error("Negative spline controls missed the last row or column");
}

void grazing_sun() {
    constexpr unsigned width = 254;
    const HeightField grid{width, 1, 2, std::vector<float>(width)};
    std::array<std::uint8_t, width> depth{};
    ShadowBake(grid, {-3, 0, 0}, width, 1, depth).terrain();
    // First contact at x=1 rounds to cell zero. The last origin, x=253,
    // reaches x=503 on step 250 and rounds the other way to cell 252.
    for (unsigned x = 0; x < width; ++x)
        if (depth[x] != (x <= 252 ? 255 : 0))
            throw std::runtime_error("Grazing shadows lost equality, half-cell rounding or the ray limit");
}

void grazing_border() {
    // The only launch column is x=0. Its first step to x=-1 still
    // rounds into column zero; every later step is outside the map.
    const auto coverage = [](float height) {
        const HeightField grid{2, 2, 1, {height, height, height, height}};
        std::array<std::uint8_t, 1> depth{};
        ShadowBake(grid, {1, 0, 0}, 1, 1, depth).terrain();
        return depth[0];
    };
    // G 1004acd9 stores the launch Y as float, but 1004a99e compares
    // against the unrounded spline. The weights at z=0 and 1 sum to
    // just over one: the ray clears the +1 plane but is below the -1 plane.
    if (coverage(1) != 255 || coverage(-1) != 0)
        throw std::runtime_error("Grazing border ray lost the negative tie or rounded the terrain stop");
}

void sloping_ground() {
    const HeightField grid{6, 1, 2, {0, 0, 12, 0, 0, 0}};
    std::array<std::uint8_t, 6> depth{};
    ShadowBake(grid, {-4, -3, 0}, 6, 1, depth).terrain();
    // The first successful launch at x=3 advances 0.8 across and 0.6
    // down. The returning slope stops all rays before the last cell.
    if (depth != std::array<std::uint8_t, 6>{0, 0, 255, 255, 255, 0})
        throw std::runtime_error("Oblique terrain shadow did not stop at the collision spline");
}

void outside_launch() {
    const HeightField grid{2, 6, 1, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, -3, -3}};
    std::array<std::uint8_t, 3> depth{};
    ShadowBake(grid, {0, -3, 4}, 1, 3, depth).terrain();
    // Starts through z=5 hit the ground immediately. From z=6 the first
    // sample at 5.2 is outside, then 4.4 enters the bottom row in air.
    if (depth[2] != 255 || depth[0] != 0)
        throw std::runtime_error("Discarded an incoming off-map shadow or wrapped its coordinates");
}

void launch_rectangle() {
    constexpr unsigned width = 6, height = 1026;
    const HeightField grid{width, height, 2, std::vector<float>(width * height)};
    std::array<std::uint8_t, width * height> depth{};
    ShadowBake(grid, {0, 2, 0}, width, height, depth).terrain();
    // A vertical ray rising from the surface marks exactly the launch
    // footprint: x=0..5 and z=0..2047 in world metres, rounded to even.
    for (unsigned z = 0; z < height; ++z)
        for (unsigned x = 0; x < width; ++x)
            if (depth[z * width + x] != (x <= 2 && z <= 1024 ? 255 : 0))
                throw std::runtime_error("Shadow launches used map extent instead of original world bounds");
}
} // namespace

int main() try {
    border_controls();
    grazing_sun();
    grazing_border();
    sloping_ground();
    outside_launch();
    launch_rectangle();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
