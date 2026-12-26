#pragma once
#include "trajectory.hpp"
#include "race_timing.hpp"
#include <algorithm>
#include <cmath>
#include <optional>

namespace boarder {
struct ReplayReadout {
    std::size_t elapsed_ticks;
    std::optional<double> speed_kmh;
    bool marked_clock;

    std::size_t displayed_centiseconds() const {
        return marked_clock ? ReplayClock(elapsed_ticks).displayed_centiseconds() : elapsed_ticks;
    }
};

// G 10045530..1004555e: the speedometer reads all three velocity
// components, not the signed board speed. Round the squared length first.
inline double live_speed_kmh(const glm::vec3& velocity) {
    const double x = velocity.x, y = velocity.y, z = velocity.z;
    const float squared = static_cast<float>(x * x + (y * y + z * z));
    return std::sqrt(double(squared)) * 3.6f;
}

// Three-marker downhill recordings include a lead-in and a post-finish runout.
// Other layouts have no proven start marker: show file time, never a race result.
inline ReplayReadout replay_readout(const Trajectory& route, std::size_t index) {
    const auto& here = route.points.at(index);
    ReplayReadout result{index, {}, false};
    if (route.markers.size() == 3) {
        const auto start = route.markers.front();
        result.elapsed_ticks = std::clamp<std::size_t>(index, start, route.markers.back()) - start;
        result.marked_clock = true;
    }
    if (index + 1 < route.points.size()) {
        const auto& next = route.points[index + 1];
        const auto step = std::hypot(double(next.x) - here.x, double(next.y) - here.y, double(next.z) - here.z);
        result.speed_kmh = step * 100 * 3.6;
    }
    return result;
}
} // namespace boarder
