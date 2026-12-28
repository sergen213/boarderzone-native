#pragma once
#include "trajectory.hpp"

#include <optional>

namespace boarder {
class RouteRecorder {
public:
    void sample(float x, float z, float jump_pulse, std::optional<float> object_radius);
    std::span<const AiRoutePoint> points() const { return points_; }
    bool finish();

private:
    static constexpr unsigned period = 50;
    std::vector<AiRoutePoint> points_;
    unsigned ticks_to_point_ = period;
    unsigned contact_ticks_ = 0;
    bool active_ = true;
};
} // namespace boarder
