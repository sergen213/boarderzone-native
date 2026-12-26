#pragma once
#include "ride_animation.hpp"
#include <cstdint>
#include <glm/vec3.hpp>
#include <vector>

namespace boarder {
class Installation;
class RideSurface;
struct Setting;

// Cached uncorrected skeleton, scaled to world units in the rider's local
// game axes, including the frame's output-Z flip. Helpers are skin points,
// not the ankle offsets used for the two terrain queries.
struct RideLegPose {
    glm::vec3 left_foot, right_foot;
    glm::vec3 left_helper, right_helper, triangle;
};

class RideLegs {
public:
    explicit RideLegs(const Installation& game);
    explicit RideLegs(const std::vector<Setting>& settings);
    void reset();

    // Prime once after reset, then advance after each physics tick. Pass the
    // destination state during blends. Returns absolute displayed Y; the
    // two rounded subtractions cannot be replaced by one combined shift.
    // Draw amplitudes from the same stream as controller and pilot updates.
    float step(ReplayAnimation& frame, int probe_state, const RideLegPose& pose, float half_width,
               const RideSurface& surface, const DownhillState& ride, const DownhillResult& result,
               std::uint32_t& seed);

private:
    double tremor(float speed, float acceleration, std::uint32_t& seed);

    float foot_offset_, max_amplitude_, min_fraction_, relative_frequency_;
    AnimationRamp speed_gain_, acceleration_gain_;
    float phase_ = 0, amplitude_ = 0;
    float left_ = 0, right_ = 0, fall_shift_ = 0;
    bool sample_ = true;
};
} // namespace boarder
