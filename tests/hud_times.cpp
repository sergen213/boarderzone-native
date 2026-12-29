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
    if (!at.holding || at.current ||
        at.target.value().text(buffer) != "00:20:00" || at.countdown != 8 ||
        at.gap.value().text(buffer) != "-00:01:00" || past.holding ||
        past.current.value().text(buffer) != "00:12:01" || !past.gap)
        throw std::runtime_error("A blank held clock must not stall the next target or expire the lead");
    const auto finish = hud_times(field, 61, {9, 18, 61}, 2, true, targets, 6);
    const auto short_race = hud_times(first_checkpoint, 9, {9, 0, 0}, 2, true, targets);
    const auto no_split = hud_times(time_attack, 11, {11, 0, 0}, 0, true, targets);
    if (finish.gap.value().text(buffer) != "+00:01:00" || finish.place != 6 ||
        !finish.show_record_name || finish.countdown || short_race.holding ||
        short_race.target.value().seconds != 10 || short_race.gap.value().sign != '-' ||
        short_race.place != 1 || no_split.gap)
        throw std::runtime_error("Wrong finish comparison or short-course target");
}

void practice_targets() {
    constexpr std::array empty_book{120.f, 240.f, 360.f};
    const auto read = [](std::array<float, 3> results, const std::array<float, 3>& book) {
        return hud_times(practice, 90, results, 2, false, book);
    };
    const auto start = read({}, empty_book);
    const auto first = read({25, 0, 0}, empty_book);
    const auto second = read({25, 89, 0}, empty_book);
    if (start.target.value().minutes != 2 || first.target.value().minutes != 4 ||
        second.target.value().minutes != 6 || second.current || second.gap ||
        second.holding || second.show_record_name || second.place)
        throw std::runtime_error("Practice must advance the target alone, including during a split hold");
}

void course_lengths() {
    const auto direct = hud_times(time_attack, 6, {}, 0, false, targets);
    const auto one = hud_times(time_attack, 10, {9, 0, 0}, 1, false, targets);
    const auto finish = hud_times(time_attack, 21, {9, 21, 0}, 1, true, targets);
    if (direct.target.value().seconds != 10 || direct.countdown != 4 ||
        one.target.value().seconds != 20 || one.countdown != 10 || !one.holding ||
        finish.target.value().seconds != 20 || !finish.overdue ||
        finish.gap.value().seconds != 1 || finish.gap.value().sign != '+')
        throw std::runtime_error("Short courses must not right-align targets or count the finish as a split");

    const auto missing = hud_times(field, 22, {0, 21, 0}, 2, false, targets);
    if (missing.target.value().seconds != 10 || missing.gap || missing.holding)
        throw std::runtime_error("An unrecorded first gate must stop the split count");
}

void qualification_and_hold() {
    const auto short_race = hud_times(first_checkpoint, 11, {11, 0, 0}, 1, true, targets);
    const auto judged = hud_times(timed_tricks, 22, {11, 19, 0}, 2, false, targets);
    if (short_race.holding || short_race.current.value().seconds != 11 ||
        short_race.target.value().seconds != 10 || short_race.gap.value().seconds != 1 ||
        short_race.gap.value().sign != '+' || !judged.holding || judged.current ||
        judged.gap.value().sign != '-' || judged.gap.value().seconds != 1 ||
        !judged.show_score || judged.target || !judged.show_record_name)
        throw std::runtime_error("Timed and judged qualifications use different target and hold rules");

    // The exact sum is below the next float it rounds to. The original
    // compares before rounding; a float addition would hold one sample longer.
    const auto released = hud_times(training, 17.000004f, {14.000003f, 0, 0}, 2, false, targets);
    if (released.holding || released.current.value().seconds != 17 || released.place ||
        released.target.value().seconds != 20 || !released.gap)
        throw std::runtime_error("Career practice must release its clock just beyond the exact hold boundary");
}

void displayed_clock() {
    char buffer[32];
    const auto first_draw = hud_times(time_attack, 9, {9, 0, 0}, 2, false, targets);
    if (!first_draw.holding || first_draw.current || first_draw.countdown != 12 ||
        first_draw.gap.value().text(buffer) != "-00:01:00" || first_draw.target.value().seconds != 20)
        throw std::runtime_error("First draw at a gate must leave the reset clock blank and advance comparisons");

    const auto previous = HudClock::time(8.75f);
    const auto read = [&](float elapsed) {
        return hud_times(time_attack, elapsed, {9, 0, 0}, 2, false, targets, 0, &previous);
    };
    const auto crossing = read(9);
    const auto boundary = read(12);
    const auto later = read(12.25f);
    if (!crossing.holding || crossing.current.value().text(buffer) != "00:08:75" ||
        !boundary.holding || boundary.current.value().text(buffer) != "00:08:75" ||
        boundary.gap.value().text(buffer) != "-00:01:00" || boundary.countdown != 8 ||
        later.holding || later.current.value().text(buffer) != "00:12:25")
        throw std::runtime_error("Holding must preserve the displayed digits, not the sampled gate time");
}

void missed_finish() {
    char buffer[32];
    const auto previous = HudClock::time(8.75f);
    const auto approaching = hud_times(time_attack, 12, {9, 0, 0}, 2, false, targets, 0, &previous);
    const auto crossing = hud_times(time_attack, 12, {}, 2, true, targets, 0, &previous);
    if (!approaching.holding || !approaching.gap || approaching.target.value().seconds != 20 ||
        crossing.holding || crossing.gap || crossing.current.value().text(buffer) != "00:12:00" ||
        crossing.target.value().seconds != 10 || crossing.countdown != -2 || !crossing.overdue)
        throw std::runtime_error("A missed finish must drop the split hold and gap, not the live clock");

    // A late checkpoint refills the timer with the stopped elapsed time,
    // not the finish slot. The last published digits can precede the finish
    // if the finish and the late checkpoint were in the same paint batch.
    const auto late = hud_times(time_attack, 12, {12, 0, 0}, 2, true, targets, 0, &previous);
    const auto later = hud_times(time_attack, 12, {12, 12, 0}, 2, true, targets, 0, &previous);
    if (!late.holding || late.current.value().text(buffer) != "00:08:75" ||
        late.target.value().seconds != 20 || late.gap.value().text(buffer) != "-00:20:00" || late.overdue ||
        !later.holding || later.current.value().text(buffer) != "00:08:75" ||
        later.target.value().text(buffer) != "01:00:00" || later.gap.value().text(buffer) != "-01:00:00")
        throw std::runtime_error("Late splits must advance the comparison without showing a valid finish");

    const auto qualifier = hud_times(first_checkpoint, 12, {12, 0, 0}, 2, true, targets, 0, &previous);
    if (qualifier.holding || qualifier.current.value().text(buffer) != "00:12:00" ||
        qualifier.target.value().seconds != 10 || qualifier.gap.value().text(buffer) != "+00:02:00")
        throw std::runtime_error("A late qualification split must still compare against the first target");
}

void countdown() {
    const auto read = [](float elapsed) { return hud_times(time_attack, elapsed, {}, 2, false, targets); };
    if (read(7).countdown != 4 || read(8).countdown != 2 || read(9).countdown != 2 ||
        read(10).countdown != 0 || read(10).overdue || read(10.01f).countdown != 0 ||
        !read(10.01f).overdue || read(11).countdown != 0 || read(12).countdown != -2 ||
        read(7).place || read(7).gap)
        throw std::runtime_error("Countdown ties or unrounded red threshold changed");
}

void modes() {
    const auto read = [](boarder::HudTimeMode mode) { return hud_times(mode, 13, {9, 0, 0}, 2, false, targets, 2); };
    const auto peer = read(network), free = read(practice), scored = read(tricks), qualifier = read(timed_tricks);
    if (peer.place != 2 || read(field).place != 2 || read(first_checkpoint).place != 1 ||
        free.place || scored.place || read(solo).place || read(training).place || read(time_attack).place)
        throw std::runtime_error("Only opponents in field and network events can change the displayed rank");
    if (!peer.current || peer.target || peer.show_record_name || peer.gap || peer.countdown ||
        free.current || free.show_record_name || free.gap || !free.target ||
        !scored.show_score || !scored.show_record_name || scored.target || scored.current || scored.gap ||
        !qualifier.show_score || !qualifier.current || !qualifier.gap || qualifier.target || qualifier.place ||
        !read(solo).current || read(solo).target || read(solo).gap)
        throw std::runtime_error("Record, clock and position gates must be independent");

    const auto held_peer = hud_times(network, 10, {9, 0, 0}, 2, false, targets, 2);
    const auto held_solo = hud_times(solo, 10, {9, 0, 0}, 2, false, targets);
    if (!held_peer.holding || held_peer.current || held_peer.place != 2 ||
        held_solo.current.value().seconds != 9)
        throw std::runtime_error("Only the native solo clock reconstructs an unseen split");
}
} // namespace

int main() try {
    digits();
    special_values();
    splits();
    practice_targets();
    course_lengths();
    qualification_and_hold();
    displayed_clock();
    missed_finish();
    countdown();
    modes();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
