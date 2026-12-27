#include "hud_times.hpp"
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using boarder::HudClock;
using boarder::hud_times;
using enum boarder::HudTimeMode;
constexpr std::array targets{10.f, 20.f, 60.f};

void digits() {
    char buffer[32];
    if (HudClock::time(108.02f).text(buffer) != "01:48:01" ||
        HudClock::time(6000).text(buffer) != "100:00:00" ||
        HudClock::difference(80.f, 80.125f).text(buffer) != "-00:00:12" ||
        HudClock::difference(50.009f, 50.011f).text(buffer) != "-00:00:00" ||
        HudClock::difference(10, 10).text(buffer) != "+00:00:00")
        throw std::runtime_error("Clock truncation, width or signed lead changed");
    // Just shy of 60 s: the x87 product with the float reciprocal has
    // reached one minute but the seconds and hundredths have not rolled.
    if (HudClock::difference(61.f, 1.000001f).text(buffer) != "+01:59:99")
        throw std::runtime_error("Lead fields incorrectly derived from integer ticks");
}

void special_values() {
    constexpr float nan = std::numeric_limits<float>::quiet_NaN();
    constexpr float infinity = std::numeric_limits<float>::infinity();
    char buffer[32];
    if (HudClock::time(-61.25f).text(buffer) != "-01:15:71" ||
        HudClock::time(infinity).text(buffer) != "00:00:00" ||
        HudClock::difference(nan, 12).text(buffer) != "-00:00:00")
        throw std::runtime_error("Clock conversion lost the unsigned remainders or unordered sign");

    // A mode 5 crossing at time zero still ends the run, but the split
    // counter cannot distinguish that result from a missing checkpoint.
    const auto instant = hud_times(first_checkpoint, 0, {}, 2, true, targets);
    if (instant.gap || instant.holding || instant.target.value().seconds != 10 ||
        instant.current.value().text(buffer) != "00:00:00" || instant.place != 1)
        throw std::runtime_error("A zero-time qualifier must not invent a gap or advance the record");

    const auto missing = hud_times(time_attack, 12, {nan, 11, 0}, 2, false, targets);
    if (missing.target.value().seconds != 10 || missing.holding || missing.gap || missing.countdown != -2)
        throw std::runtime_error("An unordered checkpoint must stop the split prefix");
    const auto invalid = hud_times(time_attack, 9, {}, 2, false, {nan, 20, 60});
    const auto late = hud_times(time_attack, infinity, {}, 2, false, targets);
    if (invalid.countdown != std::numeric_limits<int>::min() || invalid.overdue ||
        late.countdown != std::numeric_limits<int>::min() || !late.overdue)
        throw std::runtime_error("Invalid countdown conversion must not decide the overdue flag");
}

void splits() {
    char buffer[32];
    const auto at = hud_times(time_attack, 12, {9, 0, 0}, 2, false, targets);
    const auto past = hud_times(time_attack, 12.01f, {9, 0, 0}, 2, false, targets);
    if (!at.holding || at.current.value().text(buffer) != "00:09:00" ||
        at.target.value().text(buffer) != "00:20:00" || at.countdown != 8 ||
        at.gap.value().text(buffer) != "-00:01:00" || past.holding ||
        past.current.value().text(buffer) != "00:12:01" || !past.gap)
        throw std::runtime_error("Held split must not stall the next target or expire the lead");
    const auto finish = hud_times(field, 61, {9, 18, 61}, 2, true, targets);
    const auto short_race = hud_times(first_checkpoint, 9, {9, 0, 0}, 2, true, targets);
    const auto no_split = hud_times(time_attack, 11, {11, 0, 0}, 0, true, targets);
    if (finish.gap.value().text(buffer) != "+00:01:00" || !finish.show_place ||
        !finish.show_record_name || finish.countdown || short_race.holding ||
        short_race.target.value().seconds != 10 || short_race.gap.value().sign != '-' ||
        !short_race.show_place || no_split.gap)
        throw std::runtime_error("Wrong finish comparison or short-course target");
}

void countdown() {
    const auto read = [](float elapsed) { return hud_times(time_attack, elapsed, {}, 2, false, targets); };
    if (read(7).countdown != 4 || read(8).countdown != 2 || read(9).countdown != 2 ||
        read(10).countdown != 0 || read(10).overdue || read(10.01f).countdown != 0 ||
        !read(10.01f).overdue || read(11).countdown != 0 || read(12).countdown != -2 ||
        read(7).show_place || read(7).gap)
        throw std::runtime_error("Countdown ties or unrounded red threshold changed");
}

void modes() {
    const auto read = [](boarder::HudTimeMode mode) { return hud_times(mode, 10, {9, 0, 0}, 2, false, targets); };
    const auto peer = read(network), free = read(practice), scored = read(tricks), qualifier = read(timed_tricks);
    if (!peer.current || !peer.show_place || peer.target || peer.show_record_name || peer.gap || peer.countdown ||
        free.current || free.show_record_name || free.gap || !free.target ||
        !scored.show_score || !scored.show_record_name || scored.target || scored.current || scored.gap ||
        !qualifier.show_score || !qualifier.current || !qualifier.gap || qualifier.target || qualifier.show_place ||
        !read(solo).current || read(solo).target || read(solo).gap)
        throw std::runtime_error("Record, clock and position gates must be independent");
}
} // namespace

int main() try {
    digits();
    special_values();
    splits();
    countdown();
    modes();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
