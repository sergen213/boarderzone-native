#pragma once

#include "race_timing.hpp"
#include <cmath>
#include <format>
#include <optional>

namespace boarder {
// G 10046968, same table in both editions. Qualification events (3/4)
// retain the clock; the standalone Halfpipe and Big Air events (9/10) do not.
enum class HudTimeMode {
    practice, training, timed_tricks, first_checkpoint, field, solo, time_attack, network, tricks
};

struct HudClock {
    int minutes, seconds, hundredths;
    char sign;

    // G 10045eec, 10046035, 1004617e: three separate truncations. In
    // particular, the minute multiplier is the single-precision reciprocal.
    static HudClock time(float value) {
        return {int(double(value) * (1.f / 60)), int(value) % 60, centiseconds(value) % 100, 0};
    }

    static HudClock difference(float result, float target) {
        const double magnitude = std::abs(double(result) - target);
        return {int(magnitude * (1.f / 60)), int(magnitude) % 60,
                std::abs(time_attack_gap(result, target)) % 100, result < target ? '-' : '+'};
    }

    template<std::size_t N>
    std::string_view text(char (&buffer)[N]) const {
        static_assert(N >= 16);
        char* digits = buffer;
        if (sign) *digits++ = sign;
        return {buffer, std::format_to(digits, "{:02}:{:02}:{:02}", minutes, seconds, hundredths)};
    }
};

struct HudTimes {
    std::optional<HudClock> current, target, gap;
    std::optional<int> countdown;
    bool holding = false, overdue = false;
    bool show_record_name = false, show_score = false, show_place = false;
};

// Live HUD only. The solo clock and selected ghost comparisons are native
// additions; none of the original record fields depend on ghost playback.
inline HudTimes hud_times(HudTimeMode mode, float elapsed, const std::array<float, 3>& results,
                          unsigned checkpoints, bool finished, const std::array<float, 3>& targets) {
    using enum HudTimeMode;
    HudTimes out;
    out.show_place = mode == first_checkpoint || mode == field || mode == network;
    out.show_record_name = mode != network && mode != practice && mode != solo;
    out.show_score = mode == tricks || mode == timed_tricks;
    if (mode == tricks) return out;

    // B 41dc94 / 437141: career practice shows times but no placing.
    // G 1007f910 stops before the finish slot. G 10045e07 forces the
    // short race's target to the first gate even after crossing it.
    unsigned passed = 0;
    while (passed < checkpoints && results[passed] != 0) ++passed;
    const unsigned next = mode == first_checkpoint ? 0 : passed;
    if (!out.show_score && mode != network && mode != solo)
        out.target = HudClock::time(targets[next]);
    if (mode == practice) return out;

    // G 10046006..35 leaves the previous label untouched through +3 s.
    // Use the gate sample to reconstruct that label without render history.
    out.holding = next && elapsed <= double(results[next - 1]) + 3;
    out.current = HudClock::time(out.holding ? results[next - 1] : elapsed);
    if (mode == network || mode == solo) return out;

    // G 1004610b..69 requires an actual split even on the final update.
    // The finish selects the next slot, not the previous split.
    if (passed) {
        const unsigned index = finished || mode == first_checkpoint ? next : next - 1;
        out.gap = HudClock::difference(results[index], targets[index]);
    }
    if (mode == time_attack) {
        // G 100463aa..d3 spills after subtracting 0.5, then FISTP and
        // negate. G 100464ca tests a separate spill of the original delta.
        const double delta = double(elapsed) - targets[next];
        out.countdown = -int(std::nearbyint(float(delta - .5)));
        out.overdue = float(delta) > 0;
    }
    return out;
}
} // namespace boarder
