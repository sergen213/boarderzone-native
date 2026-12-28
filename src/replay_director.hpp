#pragma once
#include "follow_camera.hpp"
#include <optional>

namespace boarder {
struct LiveFrame;
struct ReviewFrame;
enum class CourseShot { Spectator, Countdown, Finish };

// Only the terrain is borrowed; objects is the event's Object_Data.txt.
// Keep live shot history separate from the spectator's replay clock.
class ReplayDirector {
public:
    ReplayDirector(const HeightField& terrain, const Settings& objects, bool enhanced = false);
    bool available() const { return !shots_.empty(); }
    void reset();
    // Once per 100 Hz update. Rails zoom about the previous displayed
    // position but select and aim at the current one.
    ChasePose step(const LiveFrame& rider, CourseShot shot = CourseShot::Spectator, float fade_seconds = 1.f);
    ChasePose step_review(glm::vec3 position);
    ChasePose preview_review(glm::vec3 position) const;
    // Capture the displayed pose before a cut, including any fade already in progress.
    void begin_transition(glm::vec3 position, ChasePose previous, float seconds);
    // Previewing a blend does not consume its fade tick.
    ChasePose transition(glm::vec3 position, ChasePose chase, bool advance = true);
    float speed(float requested = 1.f) const; // Effective rate for the next actor pass.

private:
    struct Curve {
        float value, increment;
        int remaining;
        float advance();
    };
    struct Shot {
        glm::vec3 position, travel;
        int travel_ticks;
        double range_squared;
        Curve zoom, roll, speed;
    };
    std::size_t select(glm::vec3 position, CourseShot shot) const;
    ChasePose step(glm::vec3 position, glm::vec3 zoom_anchor, CourseShot shot, float fade_seconds);
    ChasePose step_shot(Shot& shot, glm::vec3 position, glm::vec3 zoom_anchor) const;

    const HeightField& terrain_;
    bool enhanced_;
    std::vector<Shot> shots_;
    static constexpr std::size_t no_shot = std::size_t(-1);
    std::size_t countdown_ = no_shot, finish_ = no_shot, selected_;
    Shot current_{};
    ChasePose relative_shot_{};
    float fade_seconds_ = 0, fade_remaining_;
};

class LiveRide;
// Indexed by stable native ID (chase views first, head last). The links
// follow the authored list; endpoints and views without a fallback link to themselves.
struct CameraView {
    std::size_t nearer, farther, on_fall;
};
struct CameraSettings {
    Settings entries;
    std::vector<CameraView> views;
    std::size_t initial_view;
};
CameraSettings camera_order(Settings entries, bool include_head = true, std::optional<int> selected = std::nullopt);
CameraSettings camera_settings(const Installation& game, bool halfpipe, std::optional<int> selected, bool include_head);

// Each instance owns its filter history. CPU recovery uses the default
// observer independently of window size, spectator mode and user zoom.
struct LiveCamera {
    std::vector<ChaseCamera> cameras;
    std::optional<FirstPersonCamera> head;
    std::size_t selected, active;
    std::vector<CameraView> views;
    ChasePose pose{};
    ReplayDirector director;
    float fade, cone_depth;
    bool full_race;
    std::optional<CourseShot> shot;

    // Simulation observers keep view 1; the live presentation passes its
    // optional override, using the authored default when absent.
    LiveCamera(const Installation& game, const LiveRide& ride, const std::string& directory,
               std::optional<int> camera = 1, float distance = 1, bool clearance = false, bool full = true);
    bool first_person() const { return !shot && active == cameras.size(); }
    std::size_t step_view(bool nearer) const { return nearer ? views[selected].nearer : views[selected].farther; }
    void change_view(std::size_t index);
    void follow(const LiveRide& ride); // One rider update, including runout.
    void refresh(const LiveRide& ride); // Same-tick view change.
    void reset(const LiveRide& ride);
    void start_review(const ReviewFrame& frame, PoseSampler& sampler);
    void follow_review(const ReviewFrame& frame, PoseSampler& sampler);
    // Replaces follow_review on a wrap cycle; the observer ring stays warm.
    void rewind_review(const ReviewFrame& frame, PoseSampler& sampler);
    void refresh_review(const ReviewFrame& frame, PoseSampler& sampler);
    bool toggle_review_view(const ReviewFrame& frame, PoseSampler& sampler);

private:
    LiveCamera(const Installation& game, const LiveRide& ride, const std::string& directory,
               const Settings& observer, std::optional<int> camera, float distance, bool clearance, bool full);
    void reset_view(std::size_t index);
    void reset_views(bool use_initial_view);
    void select_rider_view(glm::vec3 position, bool falling);
    void aim(const LiveRide& ride, bool sample_velocity);
    void aim_review(const ReviewFrame& frame, PoseSampler& sampler, bool advance);
    ChasePose chase_pose(glm::vec3 position, bool advance = true);
    const HeightField& terrain_;
    CameraVelocity velocity_;
    glm::vec3 mean_velocity_{0};
    std::size_t initial_view_;
    bool automatic_camera_;
};
} // namespace boarder
