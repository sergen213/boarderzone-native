#include "powder_field.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
using namespace boarder;
using Texel = std::array<std::uint8_t, 4>;
constexpr Texel untouched{128, 0, 0, 0};
constexpr int size = PowderField::size;
constexpr float resolution = PowderField::size / PowderField::extent;

void check(bool condition, const char* message) {
    if (!condition) throw std::logic_error(message);
}

Texel cell(std::span<const std::uint8_t> image, int x, int z) {
    const auto offset = 4 * (z * size + x);
    return {image[offset], image[offset + 1], image[offset + 2], image[offset + 3]};
}

Texel sample(std::span<const std::uint8_t> image, glm::vec2 world, glm::vec2 low = {0, 0}) {
    return cell(image, static_cast<int>((world.x - low.x) * resolution), static_cast<int>((world.y - low.y) * resolution));
}

void crossing() {
    PowderField field;
    const SnowStroke cut{{3, 8}, {13, 8}, .26f, 1.f, 0.f, 0.f, 100};
    const SnowStroke cross{{8, 4}, {8, 12}, .27f, .4f, 0.f, 0.f, 100};
    field.clear({0, 0}, 100, 0, 0);
    field.press(cut);
    const auto core = sample(field.pixels(), {8, 8});
    check(core[0] < 70 && core[1] > 0 && core[3] > 0, "The board did not leave a packed pressure groove");
    field.press(cross);
    field.press(cross);
    const auto pixels = field.pixels();
    check(sample(pixels, {8, 8}) == core, "A crossing stroke erased or stacked an already deeper groove");
    check(sample(pixels, {8, 5})[0] < 128, "The crossing stroke did not extend past the first groove");
    check(sample(pixels, {8, 8.25f})[0] > core[0] && sample(pixels, {8, 11.25f})[0] < 128,
          "The swept groove did not have a localized cross-section");
    check(sample(pixels, {2, 5}) == untouched, "An untouched patch was disturbed away from both strokes");
}

void displaced_snow_crosses_old_cut() {
    PowderField field;
    const SnowStroke cut{{3, 8}, {13, 8}, .25f, 1.f, 0.f, 0.f, 100};
    const SnowStroke sweep{{8, 5}, {8, 11}, .25f, .5f, 0.f, 0.f, 110};
    const auto at_rim = [&] { return sample(field.pixels(), {8.375f, 8.f}); };
    field.clear({0, 0}, 110, 0, 0);
    field.press(cut);
    const auto old = at_rim();
    field.press(sweep);
    const auto once = at_rim();
    check(once[0] > old[0] && once[0] < 128 && once[2] > old[2],
          "The new edge failed to pile loose powder inside the old groove");
    field.press({sweep.to, sweep.from, .25f, .5f, 0.f, 0.f, 120});
    const auto twice = at_rim();
    check(twice[0] > once[0], "A second sweep failed to add powder to the first rim");

    field.clear({0, 0}, 110, 0, 0);
    field.press(cut);
    for (int i = 0; i < 48; ++i)
        field.press({{8, 5 + i * .125f}, {8, 5 + (i + 1) * .125f}, .25f, .5f, 0.f, 0.f, 110});
    check(at_rim() == once, "Subdividing one sweep multiplied its deposit");

    field.clear({0, 0}, 110, 0, 0);
    field.press(cut);
    field.press({{8, 8}, {8, 8}, .16f, 1.f, 0.f, 1.f, 110});
    const auto landing = at_rim();
    check(landing[0] > old[0] && landing[2] > old[2], "A stationary impact left the crossing rut empty");
}

void landing_and_roughness() {
    PowderField field;
    field.clear({0, 0}, 100, 0, 0);
    field.press({{5, 7}, {5, 7}, .16f, 1.f, 0.f, 1.f, 100});
    const auto pixels = field.pixels();
    const auto core = sample(pixels, {5, 7});
    check(core[0] == 0 && core[1] > 0, "An isolated hard landing did not stamp the deepest bed");
    int rims = 0, lowest = 255, highest = 0;
    for (int z = 7 * 16 - 12; z < 7 * 16 + 12; ++z) {
        for (int x = 5 * 16 - 12; x < 5 * 16 + 12; ++x) {
            const auto p = cell(pixels, x, z);
            if (p[0] <= 132 || p[2] == 0) continue;
            ++rims;
            lowest = std::min(lowest, int(p[0]));
            highest = std::max(highest, int(p[0]));
        }
    }
    check(rims > 12 && highest - lowest > 10, "Landing did not leave a broken, loose powder rim");
    check(sample(pixels, {5, 3}) == untouched && sample(pixels, {2, 7}) == untouched,
          "A point landing turned into a streak");
    const auto bounds = field.bounds();
    check(bounds.x < 5 && bounds.y < 7 && bounds.z > 5 && bounds.w > 7 &&
          bounds.x > 3 && bounds.y > 5 && bounds.z < 7 && bounds.w < 9,
          "Visible world bounds did not follow the isolated landing footprint");

    const glm::vec2 center(5.03125f, 7.03125f), deck_axis(.40625f, 0.f);
    const auto rim = center + glm::vec2(0.f, .375f);
    field.clear({0, 0}, 100, 0, 0);
    field.press({center, center, .16f, 1.f, 0.f, 1.f, 100});
    const auto point_rim = sample(field.pixels(), rim);
    field.clear({0, 0}, 100, 0, 0);
    field.press({center - deck_axis, center + deck_axis, .16f, 1.f, 0.f, 1.f, 100});
    const auto deck_pixels = field.pixels();
    check(sample(deck_pixels, center + deck_axis)[0] == 0 && point_rim[0] > 128 && point_rim[2] > 0 &&
          sample(deck_pixels, rim) == point_rim, "A deck landing added ploughing on top of its vertical displacement");
}

void edge() {
    PowderField field;
    auto carve = SnowStroke{{3, 8}, {13, 8}, .27f, .65f, 1.f, 0.f, 100};
    const auto sides = [&](float edge) {
        field.clear({0, 0}, 100, 0, 0);
        carve.edge = edge;
        field.press(carve);
        const auto pixels = field.pixels();
        std::array<int, 4> result{};
        for (int x = 5 * 16; x < 11 * 16; ++x) {
            result[0] += cell(pixels, x, 8 * 16 + 2)[0];
            result[1] += cell(pixels, x, 8 * 16 - 3)[0];
            for (int z = 6; z <= 12; ++z) {
                result[2] += cell(pixels, x, 8 * 16 + z)[2];
                result[3] += cell(pixels, x, 8 * 16 - z - 1)[2];
            }
        }
        return result;
    };
    const auto left = sides(1.f), right = sides(-1.f);
    check(left[0] < left[1] && right[0] > right[1], "Reversing board edge did not mirror the pressure bias");
    check(left[2] > right[2] && left[3] < right[3], "Pushed powder did not follow the loaded edge");
}

void sideways_carve_and_pivot() {
    // A 3:4 heading skidding along X puts both ends well clear of the centre track.
    const SnowStroke skid{{7.75f, 8}, {8.25f, 8}, .14f, .6f, 0.f, 0.f, 100,
                          {.348f, .464f}, {.348f, .464f}};
    PowderField field;
    field.clear({0, 0}, 100, 0, 0);
    field.press(skid);
    const auto packed = [&](float x, float z) {
        const auto snow = sample(field.pixels(), {8 + x, 8 + z});
        return snow[0] < untouched[0] && snow[1] > 0;
    };
    for (float sign : {-1.f, 1.f}) {
        check(packed(sign * .348f, sign * .464f), "A sideways slide missed the swept nose or tail");
        check(!packed(sign * .348f, -sign * .464f), "A sideways slide cut a wide strip instead of the angled deck");
    }
    for (float x : {-1.75f, 0.f, 1.75f}) {
        for (float z : {-1.75f, 0.f, 1.75f}) {
            if (x != 0 || z != 0)
                check(sample(field.pixels(), {8 + x, 8 + z}) == untouched, "A skid disturbed distant powder");
        }
    }

    // Recollect the same tick, changing only one axis at a time. Neither a
    // stationary stamp nor the turn between stamps has any travel direction.
    SnowStroke turn{{8, 8}, {8, 8}, .14f, .6f, 1.f, 0.f, 110, {.58f, 0}, {.58f, 0}};
    field.clear({0, 0}, 110, 0, 0);
    field.press(turn);
    const auto horizontal = field.pixels();
    for (float x : {7.625f, 8.375f}) {
        check(sample(horizontal, {x, 8.03125f})[0] < sample(horizontal, {x, 7.96875f})[0],
              "Positive edge did not load the +Z side along the planted board");
    }
    check(!packed(.40625f, .40625f), "A stationary board cut outside its beam");

    turn.to_axis = {0, .58f};
    field.clear({0, 0}, 110, 0, 0);
    field.press(turn);
    for (float sign : {-1.f, 1.f}) {
        // Texel centres near the 45-degree tip arc, beyond the straight chord.
        check(packed(sign * .40625f, sign * .40625f), "A fixed-centre pivot missed the nose or tail arc");
        check(!packed(sign * .28125f, -sign * .28125f), "A pivot cut through an unswept corner");
    }

    const auto pivot = turn;
    turn.from_axis = turn.to_axis;
    field.clear({0, 0}, 110, 0, 0);
    field.press(turn);
    const auto vertical = field.pixels();
    check(!packed(.40625f, .40625f) && packed(0, .5f), "Changing the initial heading retained the cached pivot");
    check(sample(vertical, {7.96875f, 8.375f})[0] < sample(vertical, {8.03125f, 8.375f})[0],
          "Edge pressure did not follow the board from +Z to -X");

    PowderField shared;
    shared.clear({0, 0}, 110, 0, 0);
    shared.press(skid);
    shared.pixels();
    shared.press(pivot);
    field.clear({0, 0}, 110, 0, 0);
    field.press(pivot);
    field.press(skid);
    check(std::ranges::equal(shared.pixels(), field.pixels()) && shared.bounds() == field.bounds(),
          "Interleaving two riders changed the swept snow at the same tick");
}

void light_carve() {
    PowderField field;
    field.clear({0, 0}, 180, 0, 0);
    // Eight metres at 12.5 m/s, with no landing impulse anywhere in the run.
    for (int i = 0; i < 64; ++i) {
        const float x = 4.f + i * .125f;
        field.press({{x, 8}, {x + .125f, 8}, .14f, .16f, .5f, 0.f, 100. + i});
    }
    const auto pixels = field.pixels();
    int bed = 0, left = 0, right = 0;
    for (int x = 5 * 16; x < 11 * 16; ++x) {
        const auto loaded = cell(pixels, x, 8 * 16), light = cell(pixels, x, 8 * 16 - 1);
        check(loaded[0] <= 108 && light[0] <= 115 && loaded[0] < light[0] && loaded[1] && light[1],
              "A light carve lost its continuous packed bed or edge bias");
        int left_rim = 0, right_rim = 0;
        for (int z = -12; z < 12; ++z) {
            const auto p = cell(pixels, x, 8 * 16 + z);
            if (p[0] < 128) bed += 128 - p[0];
            else if (p[2] > 0) (z >= 0 ? left_rim : right_rim) += p[0] - 128;
        }
        check(left_rim > 0 && right_rim > 0, "A moving board left a gap in the loose shoulders");
        left += left_rim;
        right += right_rim;
    }
    check(left > right && (left + right) * 3 > bed && left + right < bed,
          "A light carve must push a substantial part of the cut to the shoulders, favouring the loaded edge");

    field.clear({0, 0}, 180, 0, 0);
    field.press({{7.6f, 8}, {8.4f, 8}, .14f, .16f, 0.f, .5f, 180});
    const auto landing = field.pixels();
    const auto depth = 128 - sample(landing, {8, 8})[0];
    check(depth >= 40 && depth <= 48 && sample(landing, {6, 8}) == untouched,
          "A partial landing gained sliding pressure or extended beyond the planted deck");
}

int lip_slope(std::span<const std::uint8_t> pixels) {
    int steepest = 0;
    for (int z = 7 * 16; z < 9 * 16; ++z) {
        for (int x = 7 * 16; x < 9 * 16; ++x) {
            const int h = cell(pixels, x, z)[0];
            steepest = std::max({steepest, std::abs(h - cell(pixels, x + 1, z)[0]),
                                 std::abs(h - cell(pixels, x, z + 1)[0])});
        }
    }
    return steepest;
}

void slump_and_refill() {
    PowderField field;
    const SnowStroke landing{{8, 8}, {8, 8}, .15f, 1.f, 0.f, 1.f, 100};
    const auto picture = [&](double tick, float wind, float snow) {
        field.clear({0, 0}, tick, wind, snow);
        field.press(landing);
        return field.pixels();
    };
    const auto fresh_slope = lip_slope(picture(100, 0.f, 0.f));
    const auto settled = picture(210, 0.f, 0.f);
    check(lip_slope(settled) + 8 < fresh_slope && sample(settled, {8, 8})[0] < 70,
          "A loose shoulder did not slump around the still-packed landing bed");
    const auto dry = sample(picture(3100, 0.f, 0.f), {8, 8});
    const auto wind = sample(picture(3100, 12.f, 0.f), {8, 8});
    const auto storm = sample(picture(3100, 12.f, 3.f), {8, 8});
    check(dry[0] < wind[0] && wind[0] <= storm[0] && storm[0] > dry[0] + 15 && storm[1] < dry[1],
          "Wind and fresh snow did not refill the groove and hide its packing");

    const auto trench_bias = [&](float wind) {
        field.clear({0, 0}, 3100, wind, 0.f);
        field.press({{2, 8}, {14, 8}, .0625f, 1.f, 0.f, 0.f, 100});
        const auto pixels = field.pixels();
        int bias = 0;
        for (int x = 4 * 16; x < 12 * 16; ++x)
            bias += cell(pixels, x, 8 * 16 - 1)[0] - cell(pixels, x, 8 * 16)[0];
        return bias;
    };
    check(trench_bias(12.f) > trench_bias(-12.f) + 4 * 8 * 16,
          "The Z component of wind did not refill the sheltered side of an X-aligned groove");

    check(sample(picture(100 + PowderField::max_age_ticks, 0.f, 0.f), {8, 8}) == untouched && field.active() == 0,
          "Expired contacts still disturbed the surface");
}

int height_above_neutral(std::span<const std::uint8_t> image, int x0, int x1, int z0, int z1) {
    int sum = 0;
    for (int z = z0; z < z1; ++z)
        for (int x = x0; x < x1; ++x) sum += std::max(0, cell(image, x, z)[0] - 128);
    return sum;
}

void body_imprint() {
    PowderField field;
    // A forearm lying along Z, set down hard: a rounded bed .10 m deep.
    const glm::vec2 a(8.03125f, 7.78125f), b(8.03125f, 8.28125f);
    field.clear({0, 0}, 100, 0, 0);
    field.press(BodyStroke{a, b, a, b, .14f, .10f, 2.f, 100, 0});
    const auto pixels = field.pixels();
    const auto bed = sample(pixels, {8.03125f, 8.03125f}), flank = sample(pixels, {8.15625f, 8.03125f});
    check(bed[0] == 64 && bed[1] > 0, "A landing limb did not press a packed bed to its depth");
    check(flank[0] > bed[0] && flank[0] < 128, "The bed under a limb is not round");
    check(sample(pixels, {8.28125f, 8.03125f})[0] > 128 && sample(pixels, {8.28125f, 8.03125f})[2] > 0,
          "Displaced snow did not heap into a loose rim");
    check(sample(pixels, {9.5f, 8.03125f}) == untouched, "A limb disturbed snow out of reach");
    // Resting without an impact only presses: nothing is thrown up.
    field.clear({0, 0}, 200, 0, 0);
    field.press(BodyStroke{a, b, a, b, .14f, .10f, 0.f, 200, 0});
    check(height_above_neutral(field.pixels(), 0, size, 0, size) == 0, "A resting limb heaped snow around itself");
}

void body_drag() {
    PowderField field;
    // A limb lying across its motion, dragged along +X in .02 m steps.
    field.clear({0, 0}, 160, 0, 0);
    for (int tick = 0; tick < 100; ++tick) {
        const float x = 6.f + .02f * tick;
        field.press(BodyStroke{{x, 7.8f}, {x, 8.2f}, {x + .02f, 7.8f}, {x + .02f, 8.2f}, .10f, .08f, 0.f,
                               double(61 + tick), 3});
    }
    const auto pixels = field.pixels();
    for (float x = 6.05f; x < 7.9f; x += .0625f)
        check(sample(pixels, {x, 8})[0] < 90, "A slow drag left a gap in its trench");
    check(height_above_neutral(pixels, int(6.4f * resolution), int(7.6f * resolution), int(8.3f * resolution), 10 * size / 16) > 0 &&
          height_above_neutral(pixels, int(6.4f * resolution), int(7.6f * resolution), 6 * size / 16, int(7.7f * resolution)) > 0,
          "A drag did not roll snow to both sides");
    const int ahead = height_above_neutral(pixels, int(8.15f * resolution), 9 * size / 16, int(7.7f * resolution), int(8.3f * resolution));
    const int behind = height_above_neutral(pixels, 5 * size / 16, int(5.87f * resolution), int(7.7f * resolution), int(8.3f * resolution));
    check(ahead > behind, "A drag did not heap more snow ahead than behind");
}

void body_and_board_order() {
    const SnowStroke cut{{5, 8}, {11, 8}, .22f, .6f, 0.f, 0.f, 100};
    // Its rim reaches into the board's groove.
    const BodyStroke limb{{8, 7.6f}, {8.4f, 7.6f}, {8, 7.6f}, {8.4f, 7.6f}, .16f, .10f, 3.f, 100, 1};
    PowderField field;
    const auto run = [&](bool board_first) {
        field.clear({0, 0}, 101, 0, 0);
        if (board_first) field.press(cut);
        field.press(limb);
        if (!board_first) field.press(cut);
        const auto pixels = field.pixels();
        int sum = 0;
        for (int x = 8 * 16; x < 8 * 16 + 7; ++x) sum += cell(pixels, x, 8 * 16 - 2)[0];
        return sum;
    };
    check(run(true) > run(false), "Equal ticks did not keep the order of board and body contacts");
    auto later = cut;
    later.tick = 101;
    field.clear({0, 0}, 101, 0, 0);
    field.press(later);
    field.press(limb);
    const std::vector<std::uint8_t> unordered(field.pixels().begin(), field.pixels().end());
    PowderField sorted;
    sorted.clear({0, 0}, 101, 0, 0);
    sorted.press(limb);
    sorted.press(later);
    check(std::ranges::equal(unordered, sorted.pixels()), "Body and board contacts did not mix by tick");
}

void body_seek_matches_play() {
    std::vector<SnowStroke> board;
    std::vector<BodyStroke> body;
    PowderField play;
    for (int tick = 0; tick < 90; ++tick) {
        // A board, and a tumbling rider's two parts beside it, at changing speeds.
        const float x = 5.f + .03f * tick, turn = .12f * tick;
        board.push_back({{x, 9}, {x + .03f, 9}, .2f, .5f, .2f, 0.f, double(tick)});
        for (std::uint32_t part = 0; part < 2; ++part) {
            const float z = 7.f + .5f * part, speed = tick < 45 ? .03f : .004f;
            const float at = 5.f + (tick < 45 ? speed * tick : 1.35f + speed * (tick - 45));
            const glm::vec2 spine(.25f * std::cos(turn), .25f * std::sin(turn));
            const glm::vec2 next(.25f * std::cos(turn + .12f), .25f * std::sin(turn + .12f));
            body.push_back({glm::vec2(at, z) - spine, glm::vec2(at, z) + spine,
                            glm::vec2(at + speed, z) - next, glm::vec2(at + speed, z) + next,
                            .08f + .08f * part, .03f + .001f * (tick % 30), tick % 37 ? 0.f : 1.5f, double(tick), part});
        }
        play.clear({0, 0}, tick, 6.f, 1.f);
        std::size_t next = 0;
        for (const auto& stroke : board) {
            play.press(stroke);
            for (; next < body.size() && body[next].tick <= stroke.tick; ++next) play.press(body[next]);
        }
        const auto pixels = play.pixels();
        if (tick % 29 && tick != 89) continue;
        PowderField seek;
        seek.clear({0, 0}, tick, 6.f, 1.f);
        next = 0;
        for (const auto& stroke : board) {
            seek.press(stroke);
            for (; next < body.size() && body[next].tick <= stroke.tick; ++next) seek.press(body[next]);
        }
        check(std::ranges::equal(pixels, seek.pixels()) && play.bounds() == seek.bounds(),
              "A seek did not reproduce the body tracks of continuous play");
    }
}

void seek_and_clear() {
    const SnowStroke early{{3, 8}, {13, 8}, .26f, 1.f, .4f, 0.f, 120};
    const SnowStroke late{{8, 5}, {8, 11}, .27f, .65f, -.3f, .4f, 195};
    PowderField sequence, seek;
    sequence.clear({0, 0}, 195, -6, 1);
    sequence.press(early);
    sequence.pixels();
    sequence.press(late);
    const auto sequential = sequence.pixels();
    seek.clear({0, 0}, 195, -6, 1);
    seek.press(late); // One rider's stream arrives before another rider's older stroke.
    seek.press(early);
    const auto direct = seek.pixels();
    check(std::equal(sequential.begin(), sequential.end(), direct.begin()) && sequence.bounds() == seek.bounds(),
          "Seeking or painting between input batches changed the surface at the same tick");

    seek.clear({4, 4}, 195, -6, 1);
    seek.press(early);
    seek.press(late);
    const auto moved = seek.pixels();
    for (int z = 7 * 16; z < 9 * 16; ++z) {
        for (int x = 7 * 16; x < 9 * 16; ++x) {
            check(cell(moved, x - 4 * 16, z - 4 * 16) == cell(sequential, x, z),
                  "Repositioning the tile changed the powder in the overlapping interior");
        }
    }

    seek.clear({4, 4}, 200, 0.f, 0.f);
    seek.press({{-100, 8}, {100, 8}, .26f, 1.f, 0.f, 1.f, 200});
    seek.press({{200, 5}, {201, 5}, .26f, 1.f, 0.f, 1.f, 200});
    const auto clear = seek.pixels();
    check(seek.active() == 0 && seek.bounds() == glm::vec4(0), "A cleared tile retained bounds or stamped invalid contacts");
    for (int z = 0; z < size; ++z) {
        for (int x = 0; x < size; ++x) check(cell(clear, x, z) == untouched, "Cleared tile retained a powder texel");
    }
}

void recollected_tracks_match_a_fresh_raster() {
    const SnowStroke first{{4, 8}, {10, 8}, .22f, .8f, .4f, 0.f, 100};
    const SnowStroke inserted{{7, 5}, {7, 12}, .20f, .9f, -.4f, .1f, 115};
    const SnowStroke last{{11, 7}, {5, 10}, .24f, .7f, .3f, .3f, 130};
    PowderField replay;
    const auto frame = [&](int tick, float wind, std::initializer_list<SnowStroke> strokes) {
        PowderField direct;
        replay.clear({0, 0}, tick, wind, .5f);
        check(replay.active() == 0 && replay.bounds() == glm::vec4(0), "Clear must hide last frame's tracks");
        direct.clear({0, 0}, tick, wind, .5f);
        for (const auto& stroke : strokes) {
            replay.press(stroke);
            direct.press(stroke);
        }
        const auto pixels = replay.pixels(), expected = direct.pixels();
        check(std::ranges::equal(pixels, expected) && replay.active() == direct.active() && replay.bounds() == direct.bounds(),
              "Recollected tracks must match a fresh raster when contacts or weather change");
    };
    frame(129, 5.f, {first});
    frame(132, 5.f, {last, first});
    frame(134, 5.f, {last, first, inserted});
    frame(142, 5.f, {first, last});
    frame(142, -5.f, {first, last});
    frame(142, -5.f, {});
    frame(149, -5.f, {first, inserted, last});
    // A field rasterised ahead of its window carries on from there.
    replay.clear({0, 0}, 150, -5.f, .5f);
    replay.press(first);
    replay.rasterize_queued();
    frame(155, -5.f, {first, inserted, last});
}
} // namespace

int main() {
    try {
        crossing();
        displaced_snow_crosses_old_cut();
        landing_and_roughness();
        edge();
        sideways_carve_and_pivot();
        light_carve();
        slump_and_refill();
        seek_and_clear();
        recollected_tracks_match_a_fresh_raster();
        body_imprint();
        body_drag();
        body_and_board_order();
        body_seek_matches_play();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
