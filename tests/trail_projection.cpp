#include "snow_contact.hpp"
#include "trail_projection.hpp"

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

bool near(float actual, float expected) {
    return std::abs(actual - expected) < 1e-5f;
}

HeightField flat(float height) {
    return {16, 16, 1, std::vector<float>(16 * 16, height)};
}

void row_geometry() {
    auto grid = flat(2);
    SnowCover cover;
    cover.trail_width[0] = 2;
    const std::array<glm::vec3, 3> previous{{{4, 2, 5}, {6, 2, 5}, {8, 2, 5}}};
    TrailProjection row;
    project_trail(row, previous, grid, cover, 4, {6, 1.5f, 7}, nullptr);
    check(near(row.points[0].x, 4) && near(row.points[2].x, 8) &&
          near(row.points[1].y, 2) && near(row.gaps[1], .5f) && row.direction.y < 0,
          "Generic trail did not use material width and travel relative to the projected center");

    // A partial row may already have overwritten the output before a later
    // tick returns to the committed position. Keep the last projected gaps.
    const auto cached = row;
    project_trail(row, previous, grid, cover, 4, {6, 12, 5}, nullptr);
    check(row.points == previous && row.gaps == cached.gaps && row.direction == cached.direction,
          "Vertical-only movement did not reuse the committed row and cached contact");

    project_trail(row, previous, grid, cover, 4, {6, 3, 4}, nullptr);
    check(near(row.points[0].x, 8) && near(row.points[2].x, 4) && row.gaps == std::array<float, 3>{},
          "Reversing travel did not swap lanes, or the buried hand acquired an absolute gap");

    for (unsigned z = 0; z < grid.rows; ++z)
        for (unsigned x = 0; x < grid.columns; ++x) grid.heights[z * grid.columns + x] = float(x);
    project_trail(row, previous, grid, cover, 4, {6, 0, 7}, nullptr);
    check(row.points[0].y < row.points[1].y && row.points[1].y < row.points[2].y &&
          row.gaps[0] < row.gaps[1] && row.gaps[1] < row.gaps[2],
          "Cross-slope mark reused the center lane's height or contact gap");
}

void endpoint_choice() {
    const SnowCover cover;
    const glm::vec3 first(3, 1, 6), second(9, 1, 6);
    const std::array<glm::vec3, 3> previous{};
    TrailProjection row;
    project_trail(row, previous, flat(2), cover, 1, first, &second);
    check(row.points[1].x == first.x, "Nonnegative first terrain elevation did not select the first hand endpoint");
    auto grid = flat(-2);
    project_trail(row, previous, grid, cover, 1, first, &second);
    check(row.points[1].x == second.x, "Two negative terrain elevations did not select the second hand endpoint");

    for (unsigned z = 0; z < grid.rows; ++z)
        for (unsigned x = 7; x < grid.columns; ++x) grid.heights[z * grid.columns + x] = 2;
    project_trail(row, previous, grid, cover, 1, first, &second);
    check(near(row.points[1].x, 10.2f) && near(row.points[1].y, 2) && near(row.gaps[1], 0),
          "Sign-changing hand probe did not start at the second endpoint or finish its partial-budget stride");
    const glm::vec3 buried(9, 3, 6);
    project_trail(row, previous, grid, cover, 1, first, &buried);
    check(row.points[1].x == buried.x && near(row.points[1].y, 2),
          "Sign-changing hand probe moved an already penetrating endpoint sideways");
}
} // namespace

int main() try {
    row_geometry();
    endpoint_choice();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
