#include "rival.hpp"

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;
constexpr EvasionTuning tuning{25, 1, .0125f, .5f, .015f};

void check(bool condition, const char* reason) {
    if (!condition) throw std::logic_error(reason);
}

RivalFrame frame(glm::vec3 position, glm::vec3 velocity = {}) {
    return {position, velocity, {1, 0, 0}, 3, 0, false, false, {0, 0, 1}};
}

void proximity() {
    auto rider = frame({2, 1, 4}, {0, 0, 3});
    auto limits = tuning;
    limits.too_short_sq = .0625f;
    const RivalFrame ignored[]{frame({2, 1, 4.25f}), frame({2, 4, 8}), frame({2, 1, 3}),
                               frame({2, 1, 6}, {0, 4, 0}), frame({2, 1, 2}, {3, 0, 0})};
    bool simplify = true;
    check(evade_rivals(rider, ignored, .2f, limits, simplify) == .2f && simplify,
          "both range endpoints excluded; at short range boundary apply speed and direction filter");

    const RivalFrame approaching[]{frame({2, 1, 6}, {3, 0, 0}), frame({2, 1, 2}, {0, 4, 0})};
    const float turn = evade_rivals(rider, approaching, 0, limits, simplify);
    check(std::abs(turn + .012180175f) < 1e-7f && !simplify,
          "equal speed ahead and faster behind both count, even directly on axis");
}

void prediction() {
    auto rider = frame({0, 0, 0}, {0, 0, 3});
    rider.right = {0, 0, -1};
    rider.forward = {1, 0, 0};
    const RivalFrame crossing[]{frame({1, 0, -.5f}, {1, 0, 2})};
    bool simplify = true;
    const float turn = evade_rivals(rider, crossing, 0, tuning, simplify);
    check(std::abs(turn - .024086764f) < 1e-7f,
          "half-second crossing uses rider axes and unpredicted squared distance");
    const RivalFrame boundary[]{frame({1, 0, -.5f}, {0, 0, 2})};
    check(evade_rivals(rider, boundary, 0, tuning, simplify) == -turn,
          "forward projection exactly at short threshold takes the negative branch");
}

void close_pass() {
    auto rider = frame({0, 0, 0}, {0, 0, 3});
    const RivalFrame nearby[]{frame({0, 0, -.5f}), frame({0, 0, .5f}, {0, 0, 4})};
    bool simplify = true;
    const float turn = evade_rivals(rider, nearby, -.95f, tuning, simplify);
    check(turn == -1 && !simplify,
          "short passes bypass speed and direction filters and together reach full lock");

    rider.speed = 0;
    simplify = true;
    check(evade_rivals(rider, nearby, .5f, tuning, simplify) == .5f && !simplify,
          "an accepted pass restores collision handling even at zero correction strength");
}

void precision() {
    // The extra squared component disappears only from the rider's stored speed.
    const auto rider = frame({}, {3, 0x1p-11f, 0});
    const RivalFrame behind[]{frame({0, 0, -2}, rider.velocity)};
    bool simplify = true;
    check(evade_rivals(rider, behind, 0, tuning, simplify) < 0 && !simplify,
          "the other rider's unrounded speed clears the stored speed threshold");

    auto banked = rider;
    banked.forward = {0, .6f, .8f};
    const RivalFrame ahead[]{frame({-.5f, .6f, .8f})};
    check(evade_rivals(banked, ahead, 0, tuning, simplify) > 0,
          "forward projection just above one must not round to the short threshold");
}

void opposing_passes() {
    const auto rider = frame({}, {0, 0, 3});
    auto left = frame({-1, 0, 2});
    left.terminal = true;
    const auto right = frame({1, 0, 2});
    const RivalFrame both[]{left, right};
    const RivalFrame reversed[]{right, left};
    auto limits = tuning;
    limits.curve_modifier = 0;
    limits.factor = .125f; // Corrections of exactly +/- .375.
    bool simplify = true;
    // Only the positive-first sum crosses 1, where the low bit rounds away.
    constexpr float initial = .875f + 0x1p-24f;
    check(evade_rivals(rider, both, initial, limits, simplify) == .875f &&
              evade_rivals(rider, reversed, initial, limits, simplify) == initial,
          "include finishers and round each turn in list order without intermediate clamping");
    check(evade_rivals(rider, {&left, 1}, initial, limits, simplify) == 1,
          "clamp the final positive steering correction");
}
} // namespace

int main() try {
    proximity();
    prediction();
    close_pass();
    precision();
    opposing_passes();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
