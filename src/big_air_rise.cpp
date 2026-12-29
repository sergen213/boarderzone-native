#include "new_downhill.hpp"

#include <cmath>

namespace boarder {
namespace {
// Integral of a cubic smoothstep, extended by its endpoint slopes (0 and 1).
float grade_transition(float distance, float length) {
    if (distance <= 0) return 0;
    if (distance >= length) return distance - length * .5f;
    const float t = distance / length;
    return distance * t * t * (1.f - .5f * t);
}
} // namespace

float big_air_rise(const DownhillDesign& design, float x, float z) {
    constexpr float kicker_start = DownhillDesign::ramp_lip - 32.f;
    constexpr float kicker_transition = 20.f, rollover_length = 8.f;
    constexpr float rollover_start = DownhillDesign::ramp_lip - rollover_length * .5f;
    constexpr float landing_start = rollover_start + rollover_length;
    constexpr float runout_transition = 20.f;
    constexpr float kicker_grade = .40f, landing_grade = .70f;
    constexpr float deck_half_width = 20.f, feather_half_width = 56.f;

    const float across = std::abs(x - DownhillDesign::center);
    if (across >= feather_half_width || z <= kicker_start) return 0;

    // Y is down: pull the approach from the base grade to an uphill kicker,
    // then let the original four-unit collision spline round off the lip.
    // Keep a downhill landing under the flight before easing back to the base.
    const float base_grade = static_cast<float>(design.grade) / 100.f;
    const float kicker_gain = base_grade + kicker_grade;
    const float landing_drop = landing_grade - base_grade;
    float rise;
    if (z <= landing_start) {
        rise = kicker_gain * grade_transition(z - kicker_start, kicker_transition)
             - (kicker_grade + landing_grade) * grade_transition(z - rollover_start, rollover_length);
    } else {
        const float landing_rise = kicker_gain * (landing_start - kicker_start - kicker_transition * .5f)
                                 - (kicker_grade + landing_grade) * rollover_length * .5f;
        const float runout_end = landing_start + landing_rise / landing_drop + runout_transition * .5f;
        rise = landing_drop * grade_transition(runout_end - z, runout_transition);
    }
    if (across <= deck_half_width) return rise;
    const float t = (feather_half_width - across) / (feather_half_width - deck_half_width);
    return rise * t * t * (3.f - 2.f * t);
}
} // namespace boarder
