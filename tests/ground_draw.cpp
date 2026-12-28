#include "ground_draw.hpp"

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void raw_row_budget() {
    GroundSurface surface{};
    surface.levels[0].columns = 8;
    surface.levels[0].rows = 10;
    const GroundBand band{0, {{0, -776, 16}, {8, -784, 16}, {-8, 0, 16}, {16, 0, 16}}};
    const glm::mat4 clip(1);
    const auto first = clip_ground_slab(surface, band, 0, {}, clip);
    check(first && first->left == 0 && first->right == 8 && first->top == 0 && first->bottom == 4,
          "A valid raw span did not retain the clipped right endpoint sample");
    check(!clip_ground_slab(surface, band, 1, {}, clip), "Intersecting the map revived a 401-sample raw span");
    check(!clip_ground_slab(surface, band, 2, {}, clip), "An edge sample alone became a slab outside the map");
    const auto final = clip_ground_slab(surface, band, 3, {}, clip);
    check(final && final->top == 8 && final->bottom == 10, "The final slab extended beyond the authored samples");
}

void custom_rows() {
    GroundSurface surface{};
    surface.step = 2.5f;
    const GroundPoint snow{0, {0, -1, 0}, 0xffffffffu, {0, 0, 255, 0}};
    surface.levels[0] = {8, 8, std::vector<GroundPoint>(81, snow), {}};
    const GroundBand band{0, {{0, 0, 8}, {8, 0, 8}}};
    glm::mat4 clip(1);
    clip[0][0] = clip[1][1] = clip[2][2] = .01f;
    GroundGeometry geometry;
    const auto emit = [&](unsigned row) {
        const auto slab = clip_ground_slab(surface, band, row, {5, -20, 4}, clip);
        check(slab.has_value(), "A fractional terrain slab lost its cells");
        const auto before = geometry.indices[0].size();
        append_ground_runs(geometry, *slab);
        const auto& indices = geometry.indices[0];
        float twice_area = 0;
        for (std::size_t i = before; i < indices.size(); i += 3) {
            const auto point = [&](std::size_t at) { return geometry.vertices[indices[at]].position; };
            const auto a = point(i), b = point(i + 1) - a, c = point(i + 2) - a;
            twice_area += std::abs(b.x * c.z - b.z * c.x);
        }
        return twice_area * .5f;
    };
    check(emit(0) == 100.f && emit(1) == 75.f,
          "Adjacent 8-unit scans overlapped or dropped cells on a 2.5-unit lattice");
    const GroundBand wide{0, {{0, -992, 8}}};
    check(!clip_ground_slab(surface, wide, 0, {}, clip), "Fractional raw width bypassed the sample limit");
}
} // namespace

int main() try {
    raw_row_budget();
    custom_rows();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
