#include "powder_field.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <iostream>
#include <stdexcept>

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
}
} // namespace

int main() {
    try {
        crossing();
        displaced_snow_crosses_old_cut();
        landing_and_roughness();
        edge();
        slump_and_refill();
        seek_and_clear();
        recollected_tracks_match_a_fresh_raster();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
