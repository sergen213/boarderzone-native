#pragma once
#include "installation.hpp"
#include "pose.hpp"
#include "trajectory.hpp"
#include "world_config.hpp"
#include <span>
#include <variant>

namespace boarder {
struct ChasePose {
    glm::vec3 eye, forward;
    float roll; // Radians about local +Z, applied after constructing the look basis.
};

// Presentation only. Subtract this rise from eye.y to see over terrain
// without changing the horizontal camera path or moving the rider.
float sightline_rise(glm::vec3 eye, glm::vec3 rider, const HeightField& ground);

// Optional live framing only. Never feed the adjusted pose back into the
// original observer filters or the simulation.
ChasePose frame_rider(glm::vec3 eye, glm::vec3 rider, const HeightField& ground, const glm::mat4& projection);

class CameraVelocity {
public:
    explicit CameraVelocity(const Settings& observer);
    void reset();
    glm::vec3 update(glm::vec3 velocity);

private:
    std::size_t window_size_, cursor_ = 0;
    std::vector<glm::vec3> velocities_;
};

// The original "fps" parent is a set of animated info-skin points, not
// a named head bone. The hidden model refreshes the points every ten ticks.
class FirstPersonCamera {
public:
    FirstPersonCamera(const Settings& camera, const Settings& observer);
    void reset();
    template<class Sample>
    void update_markers(Sample sample) {
        if (marker_phase_ == 0) markers_ = sample();
        marker_phase_ = (marker_phase_ + 1) % 10;
    }
    ChasePose step(glm::vec3 position, const glm::mat3& rotation, glm::vec3 velocity,
                   bool airborne, const HeightField& terrain);

private:
    CameraVelocity velocity_;
    glm::vec3 offset_, observer_weight_, target_weight_;
    float minimum_height_;
    unsigned marker_phase_ = 0;
    HeadMarkers markers_{};
    glm::vec3 local_up_{0}, look_{0};
};

// The unparented race camera, outside scripted views and camera transitions.
// Pass one in_game_camera block's children and the observer_config.txt settings.
class ChaseCamera {
public:
    ChaseCamera(const Settings& camera, const Settings& observer, float distance = 1.f);
    void reset();
    // Once per 100 Hz update. G 10084e90 and 10084f80: physics +3b4 and +37c.
    ChasePose step(glm::vec3 position, glm::vec3 velocity, const HeightField& terrain);

private:
    glm::vec3 direction(glm::vec3 velocity);

    glm::vec3 offset_, target_, observer_weight_, target_weight_;
    float radius_, minimum_height_, direction_fade_, safe_distance_;
    float roll_scale_, roll_max_, roll_weight_;
    CameraVelocity velocity_;
    glm::vec3 heading_{0, 0, 1}, observer_{0}, look_{0}, eye_{0};
    float roll_ = 0;
};

// A race view of a v5 recording, not the replay director. The points and
// terrain must outlive this object. Sub-tick sampling never feeds the filters.
class RecordedChaseCamera {
public:
    RecordedChaseCamera(std::span<const TrackPoint> points, const HeightField& terrain,
                        const Settings& camera, const Settings& observer, float distance = 1.f);
    RecordedChaseCamera(const Trajectory& recording, PoseSampler& sampler, const HeightField& terrain,
                        const Settings& camera, const Settings& observer);
    bool first_person() const { return sampler_ != nullptr; }
    ChasePose sample(double at);

private:
    std::span<const TrackPoint> points_;
    const HeightField& terrain_;
    std::variant<ChaseCamera, FirstPersonCamera> camera_;
    const Trajectory* recording_ = nullptr;
    PoseSampler* sampler_ = nullptr;
    std::size_t next_ = 0;
    ChasePose previous_{}, current_{};
};
} // namespace boarder
