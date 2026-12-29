#include "ground_bands.hpp"

#include <array>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;

constexpr MaterialBlend solid(unsigned id) { return {id, 255, 255, 0}; }
constexpr MaterialBlend ab{1, 2, 35, 220}, ba{2, 1, 200, 55}, cd{3, 4, 155, 100};

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

struct Terrain {
    GroundSurface surface;
    GroundBand band;
    glm::vec3 eye{0, -100, 0};
    glm::mat4 clip{1};

    Terrain(unsigned columns, unsigned rows = 1) {
        auto& grid = surface.levels[0];
        grid.columns = columns - 1;
        grid.rows = rows;
        grid.points.resize(columns * (rows + 1), {0, {0, -1, 0}, 0xffffffff, solid(1)});
        band.rows.push_back({0, 0, int(grid.columns * 2)});
        clip[0][0] = clip[1][1] = clip[2][2] = .001f;
    }

    GroundPoint& at(unsigned x, unsigned z) {
        auto& grid = surface.levels[0];
        return grid.points[z * (grid.columns + 1) + x];
    }

    GroundGeometry draw(unsigned left, unsigned right, unsigned top = 0, unsigned bottom = 1, unsigned row = 0) const {
        GroundGeometry output;
        append_ground_runs(output, {surface, band, row, left, right, top, bottom, eye, clip});
        return output;
    }
};

const hr::render::Vertex& corner(const GroundGeometry& draw, unsigned pass, unsigned index) {
    return draw.vertices[draw.indices[pass][index]];
}

void ordered_pair() {
    Terrain terrain(4);
    for (unsigned x = 0; x < 4; ++x) terrain.at(x, 0).paint = {2, 3, 220, 35};
    terrain.at(0, 1).paint = ab;
    terrain.at(1, 1).paint = ba;
    terrain.at(2, 1).paint = cd;
    terrain.at(3, 1).paint = solid(4);
    const auto entire = terrain.draw(0, 3);
    check(entire.indices[1].size() == 12 && entire.indices[18].size() == 12,
          "reversed current pair or unrelated previous paint cut a mixed run");
    check(corner(entire, 1, 5).position.x == 2 && corner(entire, 1, 11).position.x == 4,
          "first incompatible sample was not the final column of the mixed run");
    check(corner(entire, 1, 1).color == 0xff000000 && corner(entire, 18, 1).color == 0xffdbdbdb,
          "overlay-only corner invented base coverage");
    check(corner(entire, 1, 1).uv1.y == 0 && corner(entire, 18, 1).uv1.y == 220 / 256.f,
          "contact shade crossed into a missing paint layer");

    const auto shifted = terrain.draw(1, 3);
    check(shifted.indices[2].size() == 6 && shifted.indices[17].size() == 6,
          "the camera span start did not control pair ordering");
    check(corner(shifted, 2, 1).color == 0xffdbdbdb && corner(shifted, 17, 1).color == 0xff222222,
          "base match did not use the packed complementary contribution");
}

void zero_weight_and_duplicate_pairs() {
    Terrain terrain(2);
    terrain.at(0, 1).paint = solid(2);
    terrain.at(1, 1).paint = {1, 2, 0, 255};
    terrain.at(0, 0).paint = {2, 3, 200, 55};
    const auto boundary = terrain.draw(0, 1);
    check(boundary.indices[17].size() == 6 && boundary.indices[19].empty(),
          "a right sample with zero first weight lost its palette partner");
    check(corner(boundary, 17, 1).color == 0xff363636 && corner(boundary, 17, 2).color == 0xff000000,
          "zero-weight right partner changed either boundary corner's contribution");

    terrain.at(0, 1).paint = {1, 1, 128, 127};
    terrain.at(1, 1).paint = {1, 1, 128, 127};
    const auto mixed = terrain.draw(0, 1);
    check(mixed.indices[1].size() == 6 && corner(mixed, 1, 0).color == 0xfffefefe &&
          corner(mixed, 17, 0).color == 0xff000000,
          "equal-ID mixed strip was treated as an unweighted solid strip");
}

void solid_palette_and_diagonal() {
    Terrain terrain(4);
    terrain.at(2, 1).paint = solid(2);
    terrain.at(3, 1).paint = solid(2);
    terrain.at(0, 1).height = 4;
    terrain.at(0, 0).height = 1;
    terrain.at(1, 0).height = -2;
    const auto draw = terrain.draw(0, 3);
    check(draw.indices[1].size() == 18 && draw.indices[2].empty() && corner(draw, 1, 0).color == 0xffffffff,
          "solid strip changed material at an ID transition or dimmed its RGB");
    check(corner(draw, 1, 0).uv1.y == 1, "solid strip did not receive full contact shading");
    const std::array<glm::vec3, 6> first_quad{{
        {0, 4, 2}, {0, 1, 0}, {2, 0, 2}, {2, 0, 2}, {0, 1, 0}, {2, -2, 0}
    }};
    for (unsigned i = 0; i < first_quad.size(); ++i)
        check(corner(draw, 1, i).position == first_quad[i], "a nonplanar quad changed its diagonal or winding");
    terrain.surface.palette[1].void_surface = true;
    check(terrain.draw(0, 3).indices[1].empty(), "a pure Void run emitted triangles");
}

void facing() {
    Terrain terrain(6);
    terrain.eye.y = -10;
    for (unsigned z = 0; z < 2; ++z)
        for (unsigned x = 0; x < 6; ++x) terrain.at(x, z).height = x < 2 ? -20 : -40;

    // Only the second quad faces. The solid path retains it and one
    // following quad, whereas the mixed path retains the full original list.
    const auto trimmed = terrain.draw(0, 5);
    check(trimmed.indices[1].size() == 12 && corner(trimmed, 1, 0).position.x == 2 &&
          corner(trimmed, 1, 11).position.x == 6, "solid run did not trim to its facing interval");
    for (unsigned x = 0; x < 6; ++x) terrain.at(x, 1).paint = ab;
    const auto untrimmed = terrain.draw(0, 5);
    check(untrimmed.indices[1].size() == 30 && untrimmed.indices[18].size() == 30,
          "mixed run incorrectly trimmed around a facing interior quad");
    terrain.eye.y = 10;
    check(terrain.draw(0, 5).indices[1].empty(), "an entirely back-facing mixed run survived");
}

void clipped_boundaries() {
    Terrain terrain(5);
    terrain.clip[0][0] = 1;
    terrain.clip[3][0] = -5;
    const auto draw = terrain.draw(0, 4);
    check(draw.indices[1].size() == 18 && corner(draw, 1, 0).position.x == 2 &&
          corner(draw, 1, 17).position.x == 8, "clipped scan skipped a partial quad or kept a wholly clipped quad");

    terrain.clip[0][0] = 2;
    terrain.clip[3][0] = -6;
    const auto crossing = terrain.draw(0, 4);
    check(crossing.indices[1].size() == 6 && corner(crossing, 1, 0).position.x == 2 &&
          corner(crossing, 1, 2).position.x == 4, "opposite clip bits rejected a quad that crosses the frustum");
}

void list_capacity() {
    Terrain terrain(130);
    check(terrain.draw(0, 127).indices[1].size() == 127 * 6, "128-column list lost a quad");
    check(terrain.draw(0, 128).indices[1].size() == 127 * 6, "single trailing column joined two lists");
    const auto draw = terrain.draw(0, 129);
    check(draw.indices[1].size() == 128 * 6 && corner(draw, 1, 127 * 6).position.x == 256,
          "the next strip list did not restart at its own first column");
}

void wrapped_phase() {
    Terrain terrain(6, 8);
    terrain.band.rows = {{8, 6, 10}};
    terrain.surface.palette[1].scale = {.375f, .1875f};
    terrain.surface.palette[1].offset = {0, .25f};
    terrain.surface.palette[2].scale = {-.125f, .125f};
    terrain.surface.palette[2].offset = {.25f, 0};
    for (unsigned z = 5; z <= 8; ++z)
        for (unsigned x = 3; x < 6; ++x) terrain.at(x, z).paint = ab;
    const auto draw = terrain.draw(3, 5, 4, 8);
    check(corner(draw, 1, 0).uv0 == glm::vec2(.25f, .125f) &&
          corner(draw, 1, 1).uv0 == glm::vec2(.25f, -.25f) &&
          corner(draw, 1, 11).uv0 == glm::vec2(1.75f, -.25f) &&
          corner(draw, 1, 36).uv0.y == 1.25f, "ordinary UV stepped or wrapped per vertex instead of per run and band");
    check(corner(draw, 18, 0).uv0 == glm::vec2(-.5f, .25f) &&
          corner(draw, 18, 2).uv0 == glm::vec2(-.75f, .25f), "overlay inherited the base UV phase or scale");

    // A mixed previous-left corner takes the indexed boundary path even
    // though the current row itself is solid.
    terrain.at(3, 5).paint = solid(1);
    terrain.at(4, 5).paint = solid(1);
    terrain.at(3, 4).paint = ab;
    const auto boundary = terrain.draw(3, 4, 4, 5);
    check(corner(boundary, 1, 0).uv0 == glm::vec2(-.75f, .125f) &&
          corner(boundary, 1, 2).uv0 == glm::vec2(0, .125f),
          "clipped boundary did not use its right-column UV anchor");
    terrain.band.rows.insert(terrain.band.rows.begin(), GroundSpan{0, 6, 10});
    const auto later_slab = terrain.draw(3, 4, 4, 5, 1);
    check(corner(later_slab, 1, 0).uv0.y == 2.125f,
          "V phase restarted at a later slab instead of continuing from the band's first row");
}
} // namespace

int main() {
    try {
        ordered_pair(); zero_weight_and_duplicate_pairs(); solid_palette_and_diagonal();
        facing(); clipped_boundaries(); list_capacity(); wrapped_phase();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
