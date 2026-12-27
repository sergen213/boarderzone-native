#include "ground_visibility.hpp"
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;
void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void layers() {
    constexpr MaterialBlend snow{1, 99, 255, 0}, rock{2, 2, 255, 0};
    constexpr MaterialBlend bank{2, 1, 35, 220}, grass{3, 4, 127, 128};
    const auto mixed = GroundPair::choose(bank, grass, snow, rock);
    check(mixed.base == 2 && mixed.overlay == 1, "mixed row lost its palette");
    check(mixed.weights({1, 2, 114, 141}) == std::array{141u, 114u}, "reversed pair");
    check(mixed.weights({3, 2, 20, 235}) == std::array{235u, 20u}, "primary complement");
    check(mixed.weights({3, 1, 20, 235}) == std::array{0u, 235u}, "overlay-only corner");
    check(mixed.weights(grass) == std::array{0u, 0u}, "unrelated palette");
    check(GroundPair::choose(snow, bank, snow, grass).overlay == 2, "right edge must win");
    check(GroundPair::choose(snow, snow, bank, grass).overlay == 4, "heavier previous right");
    check(GroundPair::choose(snow, rock, bank, snow).overlay == 2, "previous left");
    constexpr MaterialBlend repeated_snow{1, 1, 128, 127};
    check(GroundPair::choose(snow, repeated_snow, bank, grass).overlay == 2,
          "duplicate right pair must skip the diagonal, then try previous left");
    check(GroundPair::choose(snow, rock, bank, repeated_snow).overlay == 2,
          "duplicate diagonal pair suppressed the previous left");
    check(GroundPair::choose(snow, {3, 4, 128, 127}, bank, grass).overlay == 3,
          "unrelated right pair must favor the first ID below 128 secondary weight");
    const auto solid = GroundPair::choose(snow, snow, snow, snow);
    check(ground_tint(0xff80fa01, solid.weights(snow)[0]) == 0xff80fa01, "solid color was dimmed");
    check(ground_tint(0xff80fa01, 255) == 0xff7ff900 && ground_tint(0xffffffff, 128) == 0xff7f7f7f,
          "packed weight must truncate in each channel");
}

void regions() {
    const auto mesh = parse_settings("level.txt", "_distance_2__=45;distance_5__=120;");
    const auto standard = GroundDetail::read(mesh, 2);
    const glm::vec3 eye(256, 0, 256);
    glm::mat4 view(1), projection(1);
    view[1][1] = view[2][2] = -1; // +Z forward, -Y up
    const auto chunk = [&](const GroundVisibility& ground, float x, float z, float half = 1) {
        return ground.select(eye + glm::vec3(x, 800, z), {half, half});
    };
    const GroundVisibility ground(225, standard, eye, view, projection);
    check(chunk(ground, 204, 0, 16) == 2 && !chunk(ground, 205, 0, 16),
          "retain edge chunks outside the scan but not remote mountains");
    check(!chunk(ground, -160, 160, 16) &&
          chunk(GroundVisibility(450, standard, eye, view, projection), -160, 160, 16),
          "corner rays must be normalized before projection");

    // A 45-unit split snaps down to row 40. The last strip drawn there
    // extends to 48, and the chunk on that seam must not be drawn twice.
    check(chunk(ground, 0, 48, 16) == 0 && chunk(ground, 0, 64, 16) == 1,
          "a chunk crossing a split needs the finest intersecting strip");
    check(chunk(ground, 0, 95) == 1 && chunk(ground, 0, 97) == 2, "last middle row");
    check(chunk(GroundVisibility(225, GroundDetail::read(mesh, 1), eye, view, projection), 0, 25) == 1,
          "low detail split");
    check(chunk(GroundVisibility(450, GroundDetail::read(mesh, 3), eye, view, projection), 0, 113) == 2,
          "wrong distance key alias");
    check(chunk(GroundVisibility(225, GroundDetail::read(mesh, 4), eye, view, projection), 0, 150) == 0,
          "unpartitioned terrain");

    glm::mat4 pitched = view;
    pitched[1][1] = pitched[2][2] = -.6f;
    pitched[1][2] = .8f;
    pitched[2][1] = -.8f;
    const GroundVisibility slope(225, standard, eye, pitched, projection);
    check(chunk(slope, 0, 31) == 0 && chunk(slope, 0, 33) == 1,
          "split point must follow pitch before horizontal projection");

    glm::mat4 across = view;
    across[0][0] = across[2][2] = 0;
    across[0][2] = across[2][0] = -1;
    const GroundVisibility lateral(225, standard, eye, across, projection);
    check(chunk(lateral, 39, 0) == 0 && chunk(lateral, 41, 0) == 1,
          "end of a horizontal span is not an extra row");

    projection[0][0] = .5f;
    projection[1][1] = 2;
    glm::mat4 rolled = view;
    rolled[0][0] = rolled[1][1] = 0;
    rolled[0][1] = rolled[1][0] = 1;
    check(chunk(GroundVisibility(225, standard, eye, view, projection), 32, 36) == 0 &&
          chunk(GroundVisibility(225, standard, eye, rolled, projection), 32, 36) == 2,
          "rolled wide corners must change scan coverage without dropping the chunk");
}

void scan_boundaries() {
    const glm::vec3 eye(2048, 0, 256);
    glm::mat4 view(1), projection(1);
    view[1][1] = view[2][2] = -1;
    const GroundDetail near_only{1100, 1200, 3};

    // Far corners snap to (+/-8, 808) and (+/-8, 816). At (+16, 16)
    // the outgoing edge bends by 8 over 792 or 800 units. Only the latter
    // has |sine| below .01, pulling the right edge of row zero in to 8.
    projection[0][0] = 100;
    const auto edge = eye + glm::vec3(12, 0, 4);
    check(GroundVisibility(1454, near_only, eye, view, projection).select(edge, {1, 1}) == 0 &&
          GroundVisibility(1468, near_only, eye, view, projection).select(edge, {1, 1}) == 2,
          "shallow boundary vertex must be pruned before scanning");

    projection[0][0] = 1;
    const auto row = [&](const GroundVisibility& ground, float z) {
        return ground.select(eye + glm::vec3(0, 0, z + 4), {1, 1});
    };
    // The near footprint runs from (+/-16, -16) to (+/-784, 784).
    // The 792-unit row has 397 vertices, but 800 needs 401.
    const GroundVisibility near_scan(1726, near_only, eye, view, projection);
    check(row(near_scan, 376) == 0 && row(near_scan, 384) == 2,
          "near row limit must apply before clipping to a tiny chunk");
    const GroundVisibility middle_scan(2255, {0, 1100, 3}, eye, view, projection);
    check(row(middle_scan, 792) == 1 && row(middle_scan, 800) == 2,
          "middle row limit must count four-unit intervals");
}

void scrolling() {
    constexpr glm::vec2 river(0, -.1f);
    check(ground_scroll(river, 150.75) == glm::vec2(0, -.15f), "animation followed fractional paints");
    check(ground_scroll(river, 65535).y < -.53f && ground_scroll(river, 65536) == glm::vec2(0), "word wrap");
    check(ground_scroll(river, 65636) == ground_scroll(river, 100), "seek after wrap");
}
}

int main() {
    try { layers(); regions(); scan_boundaries(); scrolling(); }
    catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
