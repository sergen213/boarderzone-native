#include "hud_tricks.hpp"
#include "trick_tracker.hpp"

#include <array>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;

void check(bool condition, const char* reason) {
    if (!condition) throw std::logic_error(reason);
}

void record_bar() {
    const auto empty = hud_score(std::span<const TrickRow>{});
    check(empty.rider == "housemarque" && hud_score(empty.value) == "0.000", "empty tricks record bar");

    std::array<TrickRow, 2> scores;
    scores[0].rider = "Akiko";
    scores[0].components = {1.02834988f, 0, 0, 2.4648478f};
    scores[1].rider = "Mike";
    scores[1].components = {1, 0, 0, 2};
    const auto ramp = hud_score(scores);
    check(ramp.rider == "Akiko" && hud_score(ramp.value) == "3.493", "Ramp record uses untruncated total");
    scores[0].components = {8.125f, 7.125f, 6.125f, 8.1875f};
    check(hud_score(hud_score(scores).value) == "29.563", "Halfpipe record rounds an exact tie up");
    check(hud_score(-3.5625f) == "-3.563", "negative score tie rounds away from zero");
    check(hud_score(9.999499f) == "9.999" && hud_score(9.999501f) == "10.000", "score rounding across ten");
}

void caption_lifetime(int side) {
    constexpr RideBasis upright{1, 0, 0, 0, 1, 0, 0, 0, 1};
    TrickTracker tracker;
    auto ticks = [&](int count) {
        while (count-- > 0) tracker.air(0, upright, false, {});
    };
    tracker.takeoff(side, false, upright, 0, 1, {});
    ticks(51);
    tracker.landing(1);
    const auto landing = hud_tricks(tracker.caption());
    check(!landing.caption.empty() && landing.x == 36 && landing.y == 290 && landing.alpha == .8f,
          "landing caption below speed row");
    ticks(201);
    tracker.fall();
    const auto late = hud_tricks(tracker.caption());
    if (side) {
        check(late.caption == "Fs Alley Oop Air ", "late wall fall replaced a good hit");
    } else {
        check(late.caption == "FALL!" && late.x == landing.x && late.y == landing.y && late.alpha == landing.alpha,
              "Ramp fall should replace the landing in place");
    }
    ticks(298);
    check(!hud_tricks(tracker.caption()).caption.empty(), "caption expired before five seconds");
    ticks(1);
    const auto expired = hud_tricks(tracker.caption());
    check(expired.caption.empty(), "caption expiry runs from landing, not fall");
}
} // namespace

int main() try {
    record_bar();
    caption_lifetime(0);
    caption_lifetime(1);
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
