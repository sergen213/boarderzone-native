#include "ride_meters.hpp"
#include "replay_readout.hpp"
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace boarder;

void check(bool ok, const char* message) { if (!ok) throw std::logic_error(message); }

void speedometer() {
    // The stored conversion factor is slightly below 3.6. Truncation
    // happens before any float store of the product, even at exactly 15 m/s.
    check(std::floor(live_speed_kmh({0, -15, 0})) == 53,
          "vertical speed must truncate the unrounded km/h product");
    // The squared length rounds up to the next float above 225. Taking
    // the square root directly from the wider sum would still show 053.
    check(std::floor(live_speed_kmh({12, 3, -8.485282f})) == 54,
          "round the squared velocity before the speedometer square root");
}

void load_strips() {
    const auto idle = ride_meter_offsets(0, -0.f, 0);
    check(!idle.jump && !idle.flip_up && !idle.flip_down && !idle.spin_left && !idle.spin_right,
          "neutral controls must leave only the frame");

    const auto charged = ride_meter_offsets(1, .25f, -.75f);
    check(charged.jump == .5f && charged.spin_left == .875f && charged.flip_up == .625f &&
              !charged.flip_down && !charged.spin_right,
          "each strip must slide independently across half of the repeating atlas");

    const auto reversed = ride_meter_offsets(.25f, -1, .5f);
    check(reversed.jump == .875f && reversed.spin_right == .5f && reversed.flip_down == .75f &&
              !reversed.flip_up && !reversed.spin_left,
          "reversing the axes must switch strips without reversing the fill");

    const auto first_tick = ride_meter_offsets(0, .01f, -.01f);
    check(!first_tick.jump && first_tick.spin_left == .995f && first_tick.flip_up == .995f,
          "small axis loads are visible before jump charge; no display dead zone");

    // The visibility test precedes subtraction from 1. A nonzero load
    // can round back to the same UV as an unscrolled texture.
    const auto tiny = ride_meter_offsets(0x1p-26f, -0x1p-26f, 0x1p-26f);
    check(tiny.jump == 1 && tiny.spin_right == 1 && tiny.flip_down == 1 &&
              !tiny.spin_left && !tiny.flip_up,
          "a rounded UV must not hide the active strip or show its opposite");

    const auto underflow = ride_meter_offsets(0x1p-149f, -0x1p-149f, -0x1p-148f);
    check(underflow.jump == 1 && underflow.spin_left == 1 && underflow.flip_up == 1 &&
              !underflow.spin_right && !underflow.flip_down,
          "test visibility before storing half-load, but choose direction after the store");

    constexpr float nan = std::numeric_limits<float>::quiet_NaN();
    const auto unordered = ride_meter_offsets(nan, nan, nan);
    check(!unordered.jump && !unordered.spin_left && !unordered.spin_right &&
              !unordered.flip_up && !unordered.flip_down,
          "unordered half-loads must clear both directions rather than scrolling an invalid UV");
}

void folded_ribbons() {
    const std::array<glm::vec3, 5> points{{{0, 0, 0}, {1, 0, 1}, {0, 1, 3}, {1, 1, 2}, {2, 0, 2}}};
    const std::array<surrender::Triangle, 3> folds{{{0, 1, 2}, {0, 2, 3}, {1, 3, 4}}};
    const auto order = ride_meter_face_order(points, folds);
    check(order.size() == 3 && order[0].second == 1 && order[1].second == 2 && order[2].second == 0,
          "equal opposite-edge depths must retain both faces in reverse source order");

    constexpr float far = std::numeric_limits<float>::max();
    const std::array<glm::vec3, 4> large{{{0, 0, -far}, {1, 0, far}, {0, 1, far}, {1, 1, far * .5f}}};
    const std::array<surrender::Triangle, 2> layers{{{0, 1, 2}, {0, 1, 3}}};
    const auto sorted = ride_meter_face_order(large, layers);
    check(sorted[0].second == 0 && sorted[0].first == far && sorted[1].first == far * .75f,
          "large finite depths must not collapse into an infinite tie before sorting");
}

void placement() {
    const auto center = ride_meter_position({0, 0, 0}, 1, {0, 0, 0});
    check(center.x == 512 && center.y == 384,
          "zero displacement must center the model origin, not its bounds");

    // Both stock On_Screen_Display blocks use the same clip-space origin.
    // Equal model distances on either axis must give equal pixel lengths.
    const glm::vec3 origin{-.7f, -.7f, 0};
    const auto anchor = ride_meter_position({0, 0, 0}, .3f, origin);
    const auto upper_left = ride_meter_position({-.5f, -.5f, 0}, .3f, origin);
    const auto lower_right = ride_meter_position({.5f, .5f, 0}, .3f, origin);
    const auto near = [](float a, float b) { return a > b - .0001f && a < b + .0001f; };
    check(near(anchor.x, 153.6f) && near(anchor.y, 115.2f),
          "the meter anchor belongs to the lower left of the 1024 by 768 viewport");
    check(near(anchor.x - upper_left.x, 76.8f) && near(upper_left.y - anchor.y, 76.8f) &&
              near(lower_right.x - anchor.x, 76.8f) && near(anchor.y - lower_right.y, 76.8f),
          "opposite ribbon vertices must stay centered and square around the translated origin");
    const auto corner = ride_meter_position({.25f, -.375f, .5f}, .5f, {-1, -1, .25f});
    check(corner.x == 64 && corner.y == 96 && corner.z == .5f,
          "meter scale and Y inversion must precede translation; preserve depth for folds");
    const auto edge = ride_meter_position({0, -.03f, 0}, 1, {-1, -1, 0});
    check(edge.y == 15.360008239746094f, "round the translated clip coordinate before viewport conversion");
}
} // namespace

int main() try {
    speedometer();
    load_strips();
    folded_ribbons();
    placement();
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
