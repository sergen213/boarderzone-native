#pragma once
#include "ride_impulse.hpp"

namespace boarder {
// Vertical finite plane between two halfpipe endpoints.
struct PipeWall {
    glm::vec3 begin, end, normal;
    float projection, inverse_length;

    PipeWall(glm::vec3 first, glm::vec3 last);
    float distance(glm::vec3 position) const;
};

struct PipeLaunch {
    int side = 0;
    glm::vec3 normal{};
};

struct HalfpipeRide {
    HalfpipeRide(const Installation& game, std::string_view directory, const HeightField& surface, float mass);
    void reset();
    void use_legacy_forecast() { legacy_forecast_ = true; }
    void landing() { if (!legacy_forecast_) forecast_.reset(); }
    void before_turn(RideBody& body, RideVelocity& velocity, const GroundControls& controls, const RideImpulseInputs& inputs);
    glm::vec3 balance_target(glm::vec3 fallback) const;
    PipeLaunch takeoff(glm::vec3 position);
    void save_motion(const RideVelocity& velocity) { if (forecast_) previous_ = velocity; }

private:
    const HeightField& terrain_;
    std::array<PipeWall, 2> walls_;
    std::optional<glm::vec3> active_;
    RideVelocity previous_{};
    float mass_, position_gain_, velocity_gain_, positive_width_, negative_width_;
    // Older recordings suspend the forecast on contact and resume it in flight.
    bool legacy_forecast_ = false;
    std::optional<unsigned> forecast_;
    glm::vec3 torque_{};
    void predict_landing(const RideBody& body, const RideVelocity& velocity);
};
} // namespace boarder
