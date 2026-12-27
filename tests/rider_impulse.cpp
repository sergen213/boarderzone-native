#include "rider_impulse.hpp"
#include <iostream>
#include <stdexcept>

namespace {
using boarder::rider_impulses;
using glm::vec3;
constexpr vec3 zero(0);

void check(bool ok, const char* message) { if (!ok) throw std::logic_error(message); }

void closing() {
    const vec3 position(0, 0, -1), first(3, 4, 4), second(-1, 1, -2);
    const auto hit = rider_impulses(position, zero, first, second, 55, 85);
    check(hit && hit->first == vec3(0, 0, -242.7661f) && hit->second == -hit->first,
          "Closing riders must exchange equal normal momentum without tangential drag");

    // At six units/s, rounding the other reciprocal first changes the last bit.
    const auto reversed = rider_impulses(zero, position, second, first, 85, 55);
    check(reversed && reversed->first == vec3(0, 0, 242.76608f) && reversed->second == -reversed->first,
          "The mass reciprocal store follows rider order");
}

void separation_limits() {
    const vec3 center(2, 3, 4);
    const auto still = rider_impulses(center, center, zero, zero, 80, 64);
    check(still && still->first == vec3(60, 0, 0) && still->second == vec3(-48, 0, 0),
          "Coincident, stationary riders need a mass-scaled push along X");

    // A nonzero distance below the usual direction epsilon still has an axis.
    // The relative speed rounds to .75f if the subtraction spills to float.
    const vec3 near(0, 0x1p-14f, 0), limit(2, .75f, -1);
    const auto slow = rider_impulses(near, zero, limit, {0, 0x1p-27f, 0}, 60, 80);
    check(slow && slow->first == vec3(0, 45, 0) && slow->second == vec3(0, -60, 0),
          "Slow separation below the unrounded cutoff must push both riders");
    check(!rider_impulses(near, zero, limit, zero, 60, 80), "At .75 the hit must be skipped");
    check(!rider_impulses(near, zero, limit, {0, -1, 0}, 60, 80), "Separating too quickly for a hit");
}

void grazing() {
    // Equal normal components: Z and Y cancel before X is added.
    // Adding X first would lose the closing speed and use the slow push.
    const vec3 position(.25f), tangent(0, 1, -1);
    const auto closing = rider_impulses(position, zero, tangent, {0x1p-55f, 0, 0}, 64, 128);
    check(closing && closing->first.x > 0 && closing->second == -closing->first,
          "A grazing approach must still exchange equal momentum");
    const auto sliding = rider_impulses(position, zero, tangent, zero, 64, 128);
    check(sliding && sliding->first.x > 0 && sliding->second == -2.f * sliding->first,
          "Exactly tangential motion must use the mass-scaled push");
}

void oblique() {
    // The stored Y difference is 1, but its separately stored square is just over 1.
    const auto hit = rider_impulses({.5f, 1.2f, -.25f}, {0, .2f, 0}, zero, zero, 60, 80);
    check(hit && hit->first == vec3(19.639608f, 39.279217f, -9.819804f) &&
          hit->second == vec3(-26.186146f, -52.372292f, 13.093073f),
          "Oblique push lost precision in the separation axis");
}
} // namespace

int main() {
    try { closing(); separation_limits(); grazing(); oblique(); }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
