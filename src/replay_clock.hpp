#pragma once
#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>

namespace boarder {
// A caller may pass the time of an exact record through float seconds.
// Snap that noise before selecting the destination pose. Between records
// G 1009eb7b stores the cursor as a float before taking its fraction.
inline double replay_display_tick(double ticks) {
    const double nearest = std::round(ticks);
    if (std::abs(ticks - nearest) <= 1e-9 + nearest * std::numeric_limits<float>::epsilon())
        return nearest;
    return float(ticks);
}

// v5 stores one position every 10 ms. Presentation only selects an existing
// sample: frame count and timer jitter never contribute to elapsed time.
inline int replay_sample(int first, int last, std::chrono::nanoseconds elapsed, double speed) {
    const double ticks = std::chrono::duration<double, std::centi>(elapsed).count() * speed;
    return first + static_cast<int>(std::clamp(ticks, 0.0, double(last - first)));
}
} // namespace boarder
