#pragma once
#include "trajectory.hpp"
#include "race_timing.hpp"
#include "replay_clock.hpp"
#include <algorithm>
#include <cmath>
#include <optional>

namespace boarder {
struct ReplayReadout {
    double elapsed_ticks;
    std::optional<double> speed_kmh;
    bool marked_clock;

    std::size_t displayed_centiseconds() const {
        return marked_clock ? ReplayClock(elapsed_ticks).displayed_centiseconds() : std::size_t(elapsed_ticks);
    }
};

// G 10045530..1004555e: the speedometer reads all three velocity
// components, not the signed board speed. Round the squared length first.
inline double live_speed_kmh(const glm::vec3& velocity) {
    const double x = velocity.x, y = velocity.y, z = velocity.z;
    const float squared = static_cast<float>(x * x + (y * y + z * z));
    return std::sqrt(double(squared)) * 3.6f;
}

// G 1009e6a0. Live recordings carry the actual event's marker count,
// including incomplete runs. A zero final word leaves the clock running.
inline double marker_ticks(std::span<const std::uint32_t> markers, float cursor) {
    if (markers.empty()) return 0;
    const double finish = markers.back();
    const double capped = finish != 0 ? std::min(double(cursor), finish) : cursor;
    return std::max(0.0, capped - markers.front());
}

// Three-marker downhill recordings include a lead-in and a post-finish runout.
// Other layouts have no proven start marker: show file time, never a race result.
inline ReplayReadout replay_readout(const Trajectory& route, double sample) {
    const auto last = route.points.size() - 1;
    sample = std::clamp(sample, 0.0, double(last));
    const float cursor = float(sample);
    ReplayReadout result{0, {}, route.markers.size() == 3};
    result.elapsed_ticks = result.marked_clock ? marker_ticks(route.markers, cursor) : std::floor(sample);

    // Velocity uses the selected pair, even at an odd tick with fraction 1.
    // A recovery cut has no meaningful speed estimate for that interval.
    const auto pair = replay_pair(route.points.size(), sample);
    if (pair.current != pair.next && !recording_cut(route.points, pair.current))
        result.speed_kmh = live_speed_kmh(replay_velocity(route.points, pair.current));
    return result;
}
} // namespace boarder
