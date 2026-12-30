#include "ground_visibility.hpp"
#include "ground_row.hpp"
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

void light_lattices() {
    HeightField grid{12, 12, 4, std::vector<float>(12 * 12)};
    std::fill_n(grid.heights.begin() + 2 * grid.columns, grid.columns, 1.e24f);
    std::fill_n(grid.heights.begin() + 3 * grid.columns, grid.columns, 12.f);
    std::fill_n(grid.heights.begin() + 4 * grid.columns, grid.columns, -1.e24f);

    // At (16,16) the fractional strip's separate outer products cancel
    // after swallowing the middle term. The integer strips cancel the
    // controls before multiplying and must retain that middle height.
    std::array<GroundSample, 49> near;
    std::array<GroundSample, 25> middle;
    std::array<GroundSample, 13> far;
    sample_ground_row(grid, 0, 2, 16, near);
    sample_ground_row(grid, 0, 4, 16, middle);
    sample_ground_row(grid, 0, 8, 16, far);
    check(near[8].height == 0 && middle[4].height == 8 && far[2].height == 8,
          "ordinary strip lighting must sample its own stride, not decimate the near spline row");
}

using Scan = std::array<GroundBand, 3>;

Scan scan(float width, GroundDetail detail, glm::vec3 eye,
          const glm::mat4& view, const glm::mat4& projection) {
    Scan bands;
    GroundVisibility(width, detail, eye, view, projection).scan(bands);
    return bands;
}

const GroundSpan* row_at(const GroundBand& band, int z) {
    const auto it = std::find_if(band.rows.begin(), band.rows.end(), [z](auto row) { return row.z == z; });
    return it == band.rows.end() ? nullptr : &*it;
}

bool span_is(const GroundBand& band, int z, int left, int right) {
    const auto* row = row_at(band, z);
    return row && row->left == left && row->right == right;
}

void scan_regions() {
    const auto mesh = parse_settings("level.txt", "_distance_2__=45;distance_5__=120;");
    const glm::vec3 eye(256, 0, 256);
    glm::mat4 view(1), projection(1);
    view[1][1] = view[2][2] = -1; // +Z forward, -Y up
    const auto standard = GroundDetail::read(mesh, 2);

    // A lower band's last row extends eight units; the upper band collects
    // a single sample there, and first covers cells on the next row.
    const auto normal = scan(225, standard, eye, view, projection);
    check(normal[0].level == 0 && normal[1].level == 1 && normal[2].level == 2 &&
          !normal[0].rows.empty() && !normal[1].rows.empty() && !normal[2].rows.empty() &&
          normal[0].rows.back().z == 296 && normal[1].rows.front().z == 296 &&
          normal[1].rows.front().left == normal[1].rows.front().right &&
          normal[1].rows.back().z == 344 && normal[2].rows.front().z == 344,
          "quality two must scan three adjacent bands in stride order");
    auto low = scan(225, GroundDetail::read(mesh, 1), eye, view, projection);
    check(low[0].level == 1 && low[1].level == 2 && low[2].level == 0 &&
          !low[0].rows.empty() && !low[1].rows.empty() && !low[2].rows.empty() &&
          low[2].rows.back().z == 272 && low[0].rows.back().z == 312,
          "quality one submits middle, far, then near at its own splits");
    const auto high = scan(450, GroundDetail::read(mesh, 3), eye, view, projection);
    check(!high[1].rows.empty() && high[1].rows.back().z == 360,
          "only the distance key with the leading underscore is defined");

    const GroundVisibility unsplit(450, GroundDetail::read(mesh, 4), eye, view, projection);
    unsplit.scan(low);
    check(low[0].level == 0 && low[1].rows.empty() && low[2].rows.empty() &&
          row_at(low[0], 416) && !row_at(scan(225, {}, eye, view, projection)[0], 416),
          "quality four must replace old bands with one normalized, unsplit footprint");

    glm::mat4 pitched = view;
    pitched[1][1] = pitched[2][2] = -.6f;
    pitched[1][2] = .8f;
    pitched[2][1] = -.8f;
    const auto slope = scan(225, standard, eye, pitched, projection);
    check(!slope[0].rows.empty() && slope[0].rows.back().z == 280,
          "split point must follow pitch before horizontal projection");

    glm::mat4 across = view;
    across[0][0] = across[2][2] = 0;
    across[0][2] = across[2][0] = -1;
    const auto lateral = scan(225, standard, eye, across, projection);
    const auto* lateral_row = row_at(lateral[0], 256);
    check(lateral_row && lateral_row->right == 296, "an X-aligned split bounds the span, not its row count");

    // Inspect the world-space scan, not just the projection matrix: the road
    // straight ahead must not disappear when the window is widened.
    const auto footprint = [&](unsigned w, unsigned h) {
        glm::mat4 lens(1);
        lens[1][1] = 4.f / 3.f;
        lens[0][0] = lens[1][1] * h / w;
        return scan(450, GroundDetail::read(mesh, 4), {1024, 0, 256}, view, lens);
    };
    const auto reference = footprint(4, 3);
    const auto last = reference[0].rows.back().z;
    const auto* center_row = row_at(reference[0], 416);
    check(center_row && row_at(footprint(5, 4)[0], last), "The center of the road vanished at 5:4");
    for (auto ratio : {glm::uvec2{16, 10}, {16, 9}, {21, 9}, {32, 9}}) {
        const auto screen = footprint(ratio.x, ratio.y);
        const auto* side = row_at(screen[0], 416);
        check(side && side->left < center_row->left && side->right > center_row->right &&
              screen[0].rows.back().z == last, "Widescreen clipped the forward or side terrain");
    }

    projection[0][0] = .5f;
    projection[1][1] = 2;
    glm::mat4 rolled = view;
    rolled[0][0] = rolled[1][1] = 0;
    rolled[0][1] = rolled[1][0] = 1;
    const auto wide = scan(225, standard, eye, view, projection);
    const auto tilted = scan(225, standard, eye, rolled, projection);
    const auto* wide_row = row_at(wide[0], 288);
    const auto* tilted_row = row_at(tilted[0], 288);
    check(wide_row && tilted_row && wide_row->right > 288 && tilted_row->right < 288,
          "roll changes the projected wide corners");

    constexpr float horizontal = .001f;
    const float vertical = std::sqrt(1 - horizontal * horizontal);
    glm::mat4 down = view;
    down[1][1] = down[2][2] = -horizontal;
    down[1][2] = vertical;
    down[2][1] = -vertical;
    const auto almost_vertical = scan(225, {}, eye, down, projection);
    check(!almost_vertical[0].rows.empty() && almost_vertical[0].rows.front().z < 256 &&
          almost_vertical[0].rows.back().z > 256, "near-vertical view stays centered on the projected cone");
    down[1][1] = down[2][2] = 0;
    down[1][2] = 1;
    down[2][1] = -1;
    const auto vertical_view = scan(225, standard, eye, down, projection);
    check(std::all_of(vertical_view.begin(), vertical_view.end(), [](const auto& band) { return band.rows.empty(); }),
          "a vertical view has no horizontal heading and must not select fallback terrain");
}

void scan_boundaries() {
    glm::mat4 view(1), projection(1);
    view[1][1] = view[2][2] = -1;

    // A small cone fits in the near rectangle. The duplicate far rays
    // move the right corner into the first stable minimum-Z position.
    const auto rectangle = scan(8, {}, {8, 0, 0}, view, projection);
    check(rectangle[0].rows.size() == 5 && span_is(rectangle[0], -16, 24, 24) &&
          span_is(rectangle[0], -8, 0, 24) && span_is(rectangle[0], 0, 0, 24) &&
          span_is(rectangle[0], 8, 0, 24) && span_is(rectangle[0], 16, 0, 24),
          "signed rows must include the stable seed and final row, and clamp only X");
    const auto thin = scan(8, {-8, 0, 2}, {8, 0, 0}, view, projection);
    check(thin[0].rows.size() == 2 && span_is(thin[0], -16, 24, 24) &&
          span_is(thin[0], -8, 0, 24), "a band one grid interval deep still has a final drawable row");
    const auto left_of_origin = scan(8, {}, {-32, 0, 0}, view, projection);
    check(left_of_origin[0].rows.size() == 5 && span_is(left_of_origin[0], 0, 0, 0) &&
          span_is(left_of_origin[0], 16, 0, 0), "collapsed X spans must retain their row positions");
    const auto collapsed = scan(8, {-16, 0, 2}, {8, 0, 0}, view, projection);
    check(collapsed[0].rows.empty(), "a split flush with the footprint's edge has no near band");

    const glm::vec3 eye(2048, 0, 256);
    const GroundDetail near_only{1100, 1200, 2};
    projection[0][0] = 100;
    // The far corners snap to (+/-8,808) or (+/-8,816). Only the
    // latter makes the right near corner straight enough to prune.
    const auto visible_corner = scan(1454, near_only, eye, view, projection);
    const auto pruned_corner = scan(1468, near_only, eye, view, projection);
    const auto* visible_row = row_at(visible_corner[0], 256);
    const auto* pruned_row = row_at(pruned_corner[0], 256);
    check(visible_row && pruned_row && visible_row->right == 2064 && pruned_row->right == 2056,
          "shallow corners must be pruned before scanning");

    projection[0][0] = 1;
    const auto wide = scan(1726, near_only, eye, view, projection);
    check(span_is(wide[0], 632, 1648, 2440) && span_is(wide[0], 640, 1648, 2448),
          "scan returns complete raw spans even when the vertex budget would reject them");

    projection[0][0] = 5.f / 6;
    const float width = 2 * std::sqrt(192.f * 192 + 2 * 160.f * 160) / 1.5733334f;
    const auto exact_edge = scan(width, {}, {0, 0, 256}, view, projection);
    // At relative Z=88 the edge from (16,-16) to (192,160) is
    // exactly X=120. Rounding the blend weight early can give 112.
    check(span_is(exact_edge[0], 344, 0, 120) && span_is(exact_edge[0], 416, 0, 192),
          "round after the full interpolation, including the final row");
}

void scan_anchor() {
    GroundVisibilityCache cache;
    Scan bands;
    glm::mat4 view(1), projection(1);
    view[1][1] = view[2][2] = -1;

    // The small cone from scan_boundaries crosses a grid line well before
    // the camera moves eight units. Measure from the last scan, not each paint.
    const auto move = [&](float x, float y = 0) {
        cache.update(8, {}, {x, y, 0}, view, projection).scan(bands);
    };
    move(39);
    move(42);
    check(span_is(bands[0], 0, 16, 48), "a short move shifted the ground scan");
    move(47);
    check(span_is(bands[0], 0, 16, 48), "exactly eight units replaced the ground scan");
    move(48);
    check(span_is(bands[0], 0, 32, 64), "accumulated movement did not replace the ground scan");
    move(47);
    check(span_is(bands[0], 0, 32, 64), "the replacement scan did not become the new anchor");
    move(47, 8);
    check(span_is(bands[0], 0, 24, 56), "vertical travel was omitted from the scan distance");

    cache.reset();
    const auto turn = [&](float sine) {
        view[0][0] = std::sqrt(1 - sine * sine);
        view[2][2] = -view[0][0];
        view[0][2] = view[2][0] = -sine;
        cache.update(225, {}, {256, 0, 256}, view, projection).scan(bands);
    };
    // Equal Z components make the forward-vector difference exactly .15f.
    turn(-.075f);
    turn(.075f);
    check(span_is(bands[0], 352, 240, 336), "the threshold turn replaced the scan");
    turn(.076f);
    check(span_is(bands[0], 352, 160, 256), "turning in place did not replace the scan");

    const auto* narrow = row_at(bands[0], 320);
    cache.reset();
    projection[0][0] = .5f;
    Scan resized;
    cache.update(225, {}, {256, 0, 256}, view, projection).scan(resized);
    const auto* wide = row_at(resized[0], 320);
    check(narrow && wide && wide->left < narrow->left && wide->right > narrow->right,
          "a resize reset retained the old projection's ground edges");
}

void village_lamp_spans() {
    // Village Easy night, 800x600. Paint 767 (tick 991) supplied the last
    // terrain scan before tick 1010. A fresh scan changes both lamp pools.
    const auto basis = [](glm::vec3 right, glm::vec3 up, glm::vec3 forward) {
        glm::mat4 view(1);
        for (int i = 0; i < 3; ++i) {
            view[i][0] = right[i];
            view[i][1] = up[i];
            view[i][2] = -forward[i];
        }
        return view;
    };
    const glm::vec3 eye991(714.047424f, -434.759918f, 299.296661f);
    const auto view991 = basis({.951431036f, -.0160014313f, .307446063f},
                               {-.197111309f, -.798783302f, .568412364f},
                               {-.236487329f, .601406157f, .763141155f});
    const glm::vec3 eye1010(713.070007f, -432.474823f, 302.401367f);
    const auto view1010 = basis({.951187491f, -.0143713243f, .308278531f},
                                {-.197572395f, -.795736790f, .572510242f},
                                {-.237080857f, .605471969f, .759734392f});
    glm::mat4 projection(1);
    projection[1][1] = 4.f / 3;
    constexpr GroundDetail standard{40, 90, 2};
    GroundVisibilityCache cache;
    Scan bands;
    cache.update(225, standard, eye991, view991, projection);
    cache.update(225, standard, eye1010, view1010, projection).scan(bands);
    check(span_is(bands[1], 328, 576, 712) && span_is(bands[2], 360, 568, 672),
          "the live Village view promoted the lamp pools to finer terrain");
    cache.reset();
    cache.update(225, standard, eye1010, view1010, projection).scan(bands);
    check(span_is(bands[1], 328, 576, 696) && span_is(bands[2], 360, 568, 656),
          "a fresh Village view inherited the previous lamp pool spans");
}

void scrolling() {
    constexpr glm::vec2 river(0, -.1f);
    check(ground_scroll(river, 150.75) == glm::vec2(0, -.15f), "animation followed fractional paints");
    check(ground_scroll(river, 65535).y < -.53f && ground_scroll(river, 65536) == glm::vec2(0), "word wrap");
    check(ground_scroll(river, 65636) == ground_scroll(river, 100), "seek after wrap");
}
}

int main() {
    try {
        layers();
        light_lattices();
        scan_regions();
        scan_boundaries();
        scan_anchor();
        village_lamp_spans();
        scrolling();
    }
    catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
