#include "route_recorder.hpp"

#include <cmath>
#include <stdexcept>
#include <utility>

namespace boarder {
void RouteRecorder::sample(float x, float z, float jump_pulse, std::optional<float> object_radius) {
    if (!active_) return;

    const bool jump = jump_pulse < 0.f || jump_pulse > 0.f;
    const bool periodic = ticks_to_point_ == 1;
    const auto added = std::size_t(jump) + std::size_t(periodic);
    if (added) {
        if (added > max_ai_route_points - points_.size())
            throw std::length_error("AI route exceeds the DAT point limit");
        if (!std::isfinite(x) || !std::isfinite(z))
            throw std::invalid_argument("AI route position is not finite");
    }

    --ticks_to_point_;
    if (object_radius) ++contact_ticks_;
    // G 1012d530 / EU 1012d490: a coincident obstacle can retag this jump.
    if (jump) points_.push_back({2, x, z, jump_pulse});
    if (!periodic) return;

    if (contact_ticks_ >= period / 2 && object_radius && *object_radius > 5.f && !points_.empty()) {
        points_.back().tag = 3;
        contact_ticks_ = 0;
    }
    points_.push_back({1, x, z, 0.f});
    ticks_to_point_ = period;
}

bool RouteRecorder::finish() {
    return std::exchange(active_, false) && points_.size() >= 10;
}
} // namespace boarder
