#include "ride_meters.hpp"
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;

void check(bool ok, const char* message) { if (!ok) throw std::logic_error(message); }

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
}

void placement() {
    const auto corner = ride_meter_position({.25f, -.375f, .5f}, .5f, {-1, -1, .25f});
    check(corner.x == 64 && corner.y == 96 && corner.z == .5f,
          "meter scale and Y inversion must precede translation; preserve depth for folds");
    const auto edge = ride_meter_position({0, -.03f, 0}, 1, {-1, -1, 0});
    check(edge.y == 15.360008239746094f, "round the translated clip coordinate before viewport conversion");
}
} // namespace

int main() try {
    load_strips();
    placement();
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
