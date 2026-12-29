#include "ground_bands.hpp"

#include <initializer_list>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;

void expect(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

struct Fixture {
    GroundSurface surface;
    GroundBand band;
    glm::mat4 clip{1};

    Fixture(unsigned level, std::initializer_list<GroundSpan> rows) : band{level, rows} {
        for (unsigned i = 0; i < surface.levels.size(); ++i) {
            auto& lattice = surface.levels[i];
            lattice.columns = lattice.rows = 32 >> i;
            const auto count = (lattice.columns + 1) * (lattice.rows + 1);
            lattice.points.resize(count);
            if (i < 2) lattice.seam_paint.resize(count, {0, 255, 255, 0});
            for (unsigned z = 0; z <= lattice.rows; ++z)
                for (unsigned x = 0; x <= lattice.columns; ++x)
                    lattice.points[index(i, x, z)] = {float((x % 2) + 2 * (z % 2)), {0, -1, 0},
                                                      0xffffffff, {0, 0, 255, 0}};
        }
        surface.seam_colors.resize(16 * 17, 0xffffffff);
    }

    std::size_t index(unsigned level, unsigned x, unsigned z) const {
        return std::size_t(z) * (surface.levels[level].columns + 1) + x;
    }

    GroundGeometry draw(unsigned row, glm::vec3 eye, unsigned left, unsigned right) const {
        GroundGeometry out;
        append_ground_seams(out, {surface, band, row, left, right, 0, surface.levels[band.level].rows, eye, clip});
        return out;
    }
    GroundGeometry draw(unsigned row, glm::vec3 eye) const {
        return draw(row, eye, 0, surface.levels[band.level].columns);
    }
};

void edge_corners(const GroundGeometry& mesh, int axis, int edge, std::initializer_list<int> along) {
    const auto& indices = mesh.indices[0];
    auto expected = along.begin();
    for (std::size_t i = 0; i < indices.size(); i += 3) {
        const auto& a = mesh.vertices[indices[i]].position;
        const auto& b = mesh.vertices[indices[i + 1]].position;
        const auto& c = mesh.vertices[indices[i + 2]].position;
        // A camera on the inside of this edge can see a perpendicular edge too.
        if (a[axis] != c[axis]) continue;
        for (const auto& p : {a, b, c}) {
            expect(expected != along.end() && p[axis] == edge && p[2 - axis] == *expected,
                   "Unexpected seam corner, order or edge");
            ++expected;
        }
    }
    expect(expected == along.end(), "Missing seam corners");
}

void horizontal(const GroundGeometry& mesh, int z, std::initializer_list<int> xs) {
    edge_corners(mesh, 2, z, xs);
}

void vertical(const GroundGeometry& mesh, int x, std::initializer_list<int> zs) {
    edge_corners(mesh, 0, x, zs);
}

void exposure() {
    const auto spans = {GroundSpan{24, 24, 40}, GroundSpan{32, 16, 48},
                        GroundSpan{40, 32, 40}, GroundSpan{48, 32, 40}};
    Fixture near(0, spans);
    horizontal(near.draw(1, {32, 0, 42}), 32, {20, 18, 16, 24, 22, 20, 44, 42, 40, 48, 46, 44});
    horizontal(near.draw(1, {32, 0, 30}), 40, {16, 18, 20, 20, 22, 24, 24, 26, 28, 28, 30, 32,
                                             40, 42, 44, 44, 46, 48});
    vertical(near.draw(1, {50, 0, 36}), 16, {32, 34, 36, 36, 38, 40});
    vertical(near.draw(1, {10, 0, 36}), 48, {36, 34, 32, 40, 38, 36});
    horizontal(near.draw(1, {32, 0, 42}, 11, 24), 32, {44, 42, 40, 48, 46, 44});
    vertical(near.draw(1, {50, 0, 36}, 10, 24), 16, {});
    near.band.rows[0] = {24, 0, 8};
    horizontal(near.draw(1, {32, 0, 42}), 32, {}); // A negative right-span start is not re-anchored.

    Fixture middle(1, spans);
    horizontal(middle.draw(1, {32, 0, 42}), 32, {24, 20, 16, 48, 44, 40});
    horizontal(middle.draw(1, {32, 0, 30}), 40, {16, 20, 24, 24, 28, 32, 40, 44, 48});
    vertical(middle.draw(1, {50, 0, 36}), 16, {32, 36, 40});
    vertical(middle.draw(1, {10, 0, 36}), 48, {40, 36, 32});
    middle.surface.levels[2].points.clear();
    expect(middle.draw(1, {50, 0, 36}).vertices.empty(), "No closure without a coarser level");

    Fixture terminal(1, {{16, 24, 40}, {24, 24, 40}, {32, 16, 48}, {40, 32, 40}});
    horizontal(terminal.draw(2, {32, 0, 30}), 40, {16, 20, 24, 24, 28, 32, 32, 36, 40, 40, 44, 48,
                                                 16, 20, 24, 24, 28, 32, 40, 44, 48});
    horizontal(terminal.draw(3, {36, 0, 38}), 48, {32, 36, 40});
}

void facing_and_layers() {
    Fixture f(0, {{32, 16, 48}});
    auto& near = f.surface.levels[0];
    for (auto& point : near.points) point.height = 0;
    near.points[f.index(0, 8, 16)].height = 2;
    near.points[f.index(0, 8, 17)].height = 4.25f;
    for (unsigned z = 18; z <= 20; ++z) near.points[f.index(0, 8, z)].height = 4;
    near.seam_paint[f.index(0, 8, 16)] = {7, 3, 140, 115};
    near.seam_paint[f.index(0, 8, 17)] = {3, 5, 96, 159};
    near.seam_paint[f.index(0, 8, 18)] = {5, 9, 200, 55};
    f.surface.levels[1].points[f.index(1, 4, 8)].color = 0xff804020;
    f.surface.levels[1].points[f.index(1, 4, 9)].color = 0xff804020;
    f.surface.seam_colors[8 * 17 + 4] = 0xffc08040;
    f.surface.palette[3] = {{.125f, .0625f}, {-.25f, 0}};
    f.surface.palette[5] = {{.0625f, .125f}, {.375f, .25f}};

    const glm::vec3 eye(17, 0, 34);
    const auto mesh = f.draw(0, eye);
    const auto& base = mesh.indices[3];
    const auto& overlay = mesh.indices[16 + 5];
    expect(base.size() == 3 && overlay.size() == 3, "Wrong transition materials or missing a pass");
    const auto& v = mesh.vertices;
    expect(v[base[0]].position == glm::vec3(16, 2, 32) && v[base[1]].position == glm::vec3(16, 4.25f, 34) &&
           v[base[2]].position == glm::vec3(16, 4, 36), "Transition heights were projected or reordered");
    expect(v[base[0]].color == 0xff391c0e && v[base[1]].color == 0xff483018 && v[base[2]].color == 0xff000000 &&
           v[overlay[0]].color == 0xff462311 && v[overlay[1]].color == 0xff774f27 &&
           v[overlay[2]].color == 0xff643219, "Wrong seam color bank or packed paint weights");
    expect(v[base[2]].uv1.y == 0 && v[overlay[2]].uv1.y > 0 &&
           v[base[1]].uv1.y + v[overlay[1]].uv1.y == 255 / 256.f,
           "Seam would apply contact shading to both layers at full weight");
    expect(v[base[0]].uv0 == glm::vec2(.75f, .125f) && v[base[1]].uv0 == glm::vec2(1.0625f, .28125f) &&
           v[base[2]].uv0 == glm::vec2(1.25f, .375f) && v[overlay[0]].uv0 == glm::vec2(.375f, .5f) &&
           v[overlay[1]].uv0 == glm::vec2(.53125f, .8125f) && v[overlay[2]].uv0 == glm::vec2(.625f, 1),
           "Transition UVs must use both passes' own phase and Y-derived step");
    expect(f.draw(0, {16, 0, 34}).vertices.empty() && f.draw(0, {15, 0, 34}).vertices.empty(),
           "Left closure was accepted on the plane or on the wrong side");

    near.seam_paint[f.index(0, 8, 16)] = {3, 255, 255, 0};
    near.seam_paint[f.index(0, 8, 17)] = {3, 255, 255, 0};
    near.seam_paint[f.index(0, 8, 18)] = {2, 7, 128, 127};
    expect(f.draw(0, eye).indices[16 + 2].size() == 3, "Pure middle did not try the last paint at the tie");
    near.seam_paint[f.index(0, 8, 16)] = {9, 255, 255, 0};
    expect(f.draw(0, eye).indices[16 + 9].size() == 3, "Pure middle did not prefer the first paint");
    near.seam_paint[f.index(0, 8, 16)] = {3, 255, 255, 0};
    near.seam_paint[f.index(0, 8, 18)] = {3, 255, 255, 0};
    const auto same = f.draw(0, eye);
    expect(same.indices[3].size() == 3 && same.indices[19].size() == 3 &&
           same.vertices[same.indices[3][0]].color == 0xff7f3f1f &&
           same.vertices[same.indices[19][0]].color == 0xff000000,
           "Equal seam materials must still use the weighted base and black overlay");
    near.points[f.index(0, 8, 17)].height = 2;
    expect(f.draw(0, {15, 0, 34}).vertices.empty(), "Camera-facing valley must fail the middle height test");
}

void pipe_wall_end() {
    Fixture f(0, {{40, 16, 48}, {48, 16, 48}});
    auto& near = f.surface.levels[0];
    for (auto& point : near.points) point.height = 0;
    // Rebase the wall lip at (244..248, 312) and the chase eye into this fixture.
    // Mirror the height triple for the other wall.
    near.points[f.index(0, 12, 28)].height = near.points[f.index(0, 20, 28)].height = 54.176f;
    near.points[f.index(0, 13, 28)].height = near.points[f.index(0, 19, 28)].height = 56.849f;
    near.points[f.index(0, 14, 28)].height = near.points[f.index(0, 18, 28)].height = 57.537f;
    horizontal(f.draw(1, {44.95f, 39.992f, 4.718f}), 56, {24, 26, 28, 36, 38, 40});
    horizontal(f.draw(1, {44.95f, 39.992f, 58}), 56, {});
}

void color_columns() {
    Fixture f(0, {{32, 16, 24}});
    auto& near = f.surface.levels[0];
    for (unsigned z = 16; z <= 20; ++z) {
        near.points[f.index(0, 8, z)].height = 0;
        near.points[f.index(0, 12, z)].height = 0;
    }
    auto& points = f.surface.levels[1].points;
    points[f.index(1, 4, 8)].color = 0xff100000;
    points[f.index(1, 5, 8)].color = 0xff002000;
    points[f.index(1, 6, 8)].color = 0xff000040;
    const auto mesh = f.draw(0, {20, 0, 42});
    horizontal(mesh, 32, {20, 18, 16, 24, 22, 20});
    const auto& indices = mesh.indices[0];
    expect(mesh.vertices[indices[1]].color == 0xff0f0000 &&
           mesh.vertices[indices[4]].color == 0xff00003f,
           "Halfway X samples must round to opposite even four-unit color columns");
}
} // namespace

int main() try {
    exposure();
    facing_and_layers();
    pipe_wall_end();
    color_columns();
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
