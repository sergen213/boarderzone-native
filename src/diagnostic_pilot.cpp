#include "diagnostic_pilot.hpp"
#include "live_ride.hpp"
#include "trajectory.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace boarder {
DiagnosticPilot::DiagnosticPilot(std::span<const TrackPoint> line) : line_(line) {
    if (line.size() <= std::size_t(nearest_)) throw std::runtime_error("Steering reference is too short");
}

RideCommand DiagnosticPilot::steer(unsigned tick, const LiveFrame& frame, bool trick_event, bool on_grid) {
    const auto p = frame.position;
    const auto distance_squared = [&](int i) {
        const double x = p.x - line_[i].x, z = p.z - line_[i].z;
        return x * x + z * z;
    };
    // Search locally to avoid cutting across the next bend on a switchback.
    double gap = distance_squared(nearest_);
    const int end = std::min(int(line_.size()), nearest_ + 250);
    for (int i = std::max(0, nearest_ - 100); i < end; ++i) {
        const double candidate = distance_squared(i);
        if (candidate < gap) {
            nearest_ = i;
            gap = candidate;
        }
    }
    if (nearest_ > best_ + 5) {
        best_ = nearest_;
        stalled_ = 0;
    } else ++stalled_;
    RideActions keys{};
    if (!frame.released && on_grid) stalled_ = 0;
    else if (tick >= 331 && !frame.falling) {
        int target = nearest_;
        const double lookahead = std::max(8., .8 * frame.speed);
        while (target + 1 < int(line_.size()) && distance_squared(target) < lookahead * lookahead) ++target;
        const auto goal = line_[target];
        const double error = std::remainder(std::atan2(double(goal.x - p.x), double(goal.z - p.z)) -
            std::atan2(double(frame.velocity.x), double(frame.velocity.z)), 2 * std::numbers::pi);
        keys.forward = frame.speed < 10;
        keys.left = error < -.06;
        keys.right = error > .06;
        keys.cant = std::abs(error) > .25;
        keys.backward = frame.speed > 29;
        keys.trick = trick_event && frame.airborne;
    }
    const bool recover = (stalled_ > 220 || frame.falling || gap > 22 * 22) &&
                         tick > last_return_ + 170 && tick > 440 && frame.released;
    if (recover) {
        stalled_ = 0;
        last_return_ = tick;
    }
    return {tick, keys, recover};
}
} // namespace boarder
