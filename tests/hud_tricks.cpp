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

void combined_trick_caption() {
    constexpr RideBasis upright{1, 0, 0, 0, 1, 0, 0, 0, 1};
    constexpr RideBasis inverted{-1, 0, 0, 0, -1, 0, 0, 0, 1};
    TrickTracker tracker;
    TrickJudge judge{};
    tracker.takeoff(0, false, upright, -.5f, 1, {});
    for (int tick = 0; tick < 50; ++tick) {
        // The first named grab wins over a later, shorter grab even if
        // neither button is down at contact (G 100aa744, 100abd50).
        tracker.begin_tick(judge, tick == 0 ? 1 : tick == 40 ? 8 : 0, false);
        tracker.air(3, tick == 24 ? inverted : upright, {0, tick == 24 ? 12.f : -12.f, 0});
    }
    tracker.landing(1);
    check(hud_tricks(tracker.caption()).caption.empty(), "early contact published a trick name");
    tracker.air(3, upright, {0, -12, 0});
    tracker.landing(1);
    check(hud_tricks(tracker.caption()).caption == "Fs 360 Frontflip Mute ",
          "the accepted landing must publish rotation, inversion and the longest retained grab together");
    tracker.finish(judge, judge_tricks(judge, tracker.hits()));
    check(hud_tricks(tracker.caption()).caption.empty(), "a score verdict must replace the active trick line");
}

void caption_lifetime(int side) {
    constexpr RideBasis upright{1, 0, 0, 0, 1, 0, 0, 0, 1};
    TrickTracker tracker;
    auto ticks = [&](int count) {
        while (count-- > 0) tracker.air(0, upright, {});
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
    combined_trick_caption();
    caption_lifetime(0);
    caption_lifetime(1);
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
