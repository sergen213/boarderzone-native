#pragma once

#include "race_timing.hpp"
#include <cmath>
#include <cstdint>
#include <format>
#include <limits>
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

    static HudClock time(float value) { return split(value, 0); }

    static HudClock difference(float result, float target) {
        const double delta = double(result) - target;
        // G 10046169 tests x87 C0: both a lead and an unordered gap select '-'.
        return split(std::abs(delta), delta >= 0 ? '+' : '-');
    }

    template<std::size_t N>
    std::string_view text(char (&buffer)[N]) const {
        static_assert(N >= 18); // Gap sign, signed 32-bit minutes and :ss:hh.
        char* digits = buffer;
        if (sign) *digits++ = sign;
        // The original %2.2d always prints at least two digits after any sign.
        if (minutes < 0)
            return {buffer, std::format_to(digits, "{:03}:{:02}:{:02}", minutes, seconds, hundredths)};
        return {buffer, std::format_to(digits, "{:02}:{:02}:{:02}", minutes, seconds, hundredths)};
    }

private:
    static HudClock split(double value, char sign) {
        // G 10045eec, 10046035, 1004617e: three separate _ftol calls.
        // The disc CRT truncates to 64 bits. The HUD keeps the low 32 bits
        // (zero on invalid conversion) and uses unsigned DIV for both remainders.
        const auto low32 = [](double v) -> std::uint32_t {
            return std::abs(v) < 0x1p63 ? std::uint32_t(std::int64_t(v)) : 0;
        };
        return {std::int32_t(low32(value * (1.f / 60))), int(low32(value) % 60),
                int(low32(value * 100) % 100), sign};
    }
};

struct HudTimes {
    std::optional<HudClock> current, target, gap;
    std::optional<int> countdown;
    bool holding = false, overdue = false;
    bool show_record_name = false, show_score = false;
    unsigned place = 0;
};

// Live HUD only. The solo clock and selected ghost comparisons are native
// additions; none of the original record fields depend on ghost playback.
inline HudTimes hud_times(HudTimeMode mode, float elapsed, const std::array<float, 3>& results,
                          unsigned checkpoints, bool crossed_finish, const std::array<float, 3>& targets,
                          unsigned field_place = 0, const HudClock* previous_clock = nullptr) {
    using enum HudTimeMode;
    HudTimes out;
    // G 10094ae9–10094c14 starts at one and counts opponents ahead.
    // Mode 5 runs alone but still draws the rank (1004651a–10046545).
    if (mode == first_checkpoint) out.place = 1;
    else if (mode == field || mode == network) out.place = field_place;
    out.show_record_name = mode != network && mode != practice && mode != solo;
    out.show_score = mode == tricks || mode == timed_tricks;
    if (mode == tricks) return out;

    // B 41dc94 / 437141: career practice shows times but no placing.
    // G 1007f910 counts consecutive splits up to 10051890's slot count
    // minus one. G 1007f780 indexes targets directly: even a finish-only
    // course starts on slot zero. Mode 5 keeps that slot (10045e07).
    unsigned passed = 0;
    // The x87 C3 test at 1007f928 stops on zero or unordered.
    while (passed < checkpoints && std::abs(results[passed]) > 0) ++passed;
    const unsigned next = mode == first_checkpoint ? 0 : passed;
    if (!out.show_score && mode != network && mode != solo)
        out.target = HudClock::time(targets[next]);
    if (mode == practice) return out;

    // G 10046006..35 skips the +38 label through split +3 s. If reset
    // (10046a59) was its last update, the label is still blank.
    out.holding = next && elapsed <= double(results[next - 1]) + 3;
    if (!out.holding) out.current = HudClock::time(elapsed);
    else if (previous_clock) out.current = *previous_clock;
    else if (mode == solo) out.current = HudClock::time(results[next - 1]);
    if (mode == network || mode == solo) return out;

    // G 1004610b..69 requires an actual split even on the final update.
    // Both hosts latch the crossing at 42665d before Paint at 425e3f.
    // A missed split clears the results, not elapsed (G 1007fa28..6d).
    // Mode 5 reports its first split as a finish (G 1007f9ab), so its gap
    // uses slot zero, never the preceding slot.
    if (passed) {
        const unsigned index = crossed_finish || mode == first_checkpoint ? next : next - 1;
        out.gap = HudClock::difference(results[index], targets[index]);
    }
    if (mode == time_attack) {
        // G 100463aa..d3 spills after subtracting 0.5, then FISTP and
        // negate. G 100464ca tests a separate spill of the original delta.
        const double delta = double(elapsed) - targets[next];
        const float rounded = std::nearbyint(float(delta - .5));
        // Invalid FISTP gives INT_MIN, which remains INT_MIN after x86 NEG.
        out.countdown = std::abs(rounded) < 0x1p31f ? -int(rounded) : std::numeric_limits<int>::min();
        out.overdue = float(delta) > 0;
    }
    return out;
}
} // namespace boarder
