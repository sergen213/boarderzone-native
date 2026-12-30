#pragma once
#include "follow_camera.hpp"
#include <chrono>
#include <optional>
#include <span>

namespace boarder {
struct LiveFrame;
struct ReviewFrame;
struct Trajectory;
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
    friend class RecordedDirector;
    static constexpr std::size_t no_shot = std::size_t(-1);
    struct Curve {
        float value, increment;
        int remaining;
        void advance();
    };
    struct Shot {
        glm::vec3 position, travel;
        int travel_ticks;
        double range_squared;
        Curve zoom, roll, speed;
        void advance();
    };
    struct RailState {
        std::size_t selected = no_shot;
        Shot current{};
    };
    std::size_t select(glm::vec3 position, CourseShot shot, std::size_t fallback = 0) const;
    Shot& select_shot(RailState& rail, glm::vec3 position, CourseShot shot, std::size_t fallback = 0) const;
    ChasePose step(glm::vec3 position, glm::vec3 zoom_anchor, CourseShot shot, float fade_seconds);
    ChasePose step_shot(Shot& shot, glm::vec3 position, glm::vec3 zoom_anchor) const;
    ChasePose shot_pose(const Shot& shot, glm::vec3 position, glm::vec3 zoom_anchor) const;

    const HeightField& terrain_;
    bool enhanced_;
    std::vector<Shot> shots_;
    std::size_t countdown_ = no_shot, finish_ = no_shot, first_spectator_ = no_shot;
    RailState rail_;
    ChasePose relative_shot_{};
    float fade_seconds_ = 0, fade_remaining_;
};

class ReplayPlayback;

// Standalone DAT course shots. The terrain and recording positions must
// outlive the director. Named samples and timed playback have separate shot histories.
class RecordedDirector {
public:
    RecordedDirector(const HeightField& terrain, const Settings& objects, const Trajectory& path, bool enhanced);
    bool available() const;
    bool has_rate_cues() const;
    ChasePose sample(double tick);

    void advance_playback(ReplayPlayback& clock, std::chrono::nanoseconds elapsed, int last);
    double playback_speed(double requested) const;
    ChasePose playback_pose(double tick);
    void suspend_playback(ReplayPlayback& clock);
    void reset_playback();

private:
    using RailState = ReplayDirector::RailState;
    static constexpr std::size_t checkpoint_stride = 64;

    glm::vec3 origin(double tick) const;
    void advance(RailState& state, double tick) const;
    const RailState& state_at(std::size_t tick);

    ReplayDirector director_;
    std::span<const TrackPoint> points_;
    bool playback_ready_ = false;
    // Each checkpoint precedes its block. Only the most recently sampled
    // block keeps every state, so reverse and nearby seeks stay cheap.
    std::vector<RailState> checkpoints_, block_;
    std::size_t block_index_ = 0;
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

struct ReviewViewStep {
    bool rewind = false, nearer = false, farther = false;
};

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
    void reset(const LiveRide& ride, const CameraVelocityHistory& history);
    // A same-course restart retains the shared ring and publishes the reset
    // pose until the first actor pass has finished.
    const CameraVelocityHistory& observer_history() const { return velocity_.history(); }
    void observe_velocity(glm::vec3 velocity);
    void reset_observer();
    void reset_observer(const CameraVelocityHistory& history);
    // Select the authored view and reset the eye without previewing a shot.
    void enter_review();
    void start_review(const ReviewFrame& frame, PoseSampler& sampler);
    void follow_review(const ReviewFrame& frame, PoseSampler& sampler, ReviewViewStep step = {});
    bool toggle_review_view(const ReviewFrame& frame, PoseSampler& sampler);

private:
    LiveCamera(const Installation& game, const LiveRide& ride, const std::string& directory,
               const Settings& observer, std::optional<int> camera, float distance, bool clearance, bool full);
    void reset_view(std::size_t index);
    void reset_views(bool use_initial_view);
    float switch_fade(std::size_t outgoing) const;
    void end_preview();
    void select_rider_view(glm::vec3 position, bool falling);
    void aim(const LiveRide& ride, bool advance);
    void observe_live_skin(const LiveRide& ride, bool advance);
    ChasePose live_head_pose(const LiveRide& ride, FirstPersonCamera& camera) const;
    void aim_review(const ReviewFrame& frame, PoseSampler& sampler, bool advance);
    ChasePose chase_pose(glm::vec3 position, bool advance = true);
    const HeightField& terrain_;
    CameraVelocity velocity_;
    glm::vec3 mean_velocity_{0};
    // A paused switch replaces only the visible view. The next observer
    // update selects from the last actual sample, even after several previews.
    struct RiderView {
        std::size_t active;
        ChasePose pose;
    };
    std::optional<RiderView> before_preview_;
    // A first-person observer hides the model for the next actor pass.
    // Its helper cadence must not change the board probes or another observer.
    struct LiveSkin {
        unsigned placement, actor_phase, phase;
        bool hidden = false;
        std::optional<ReplayAnimation> pending{};
    };
    std::optional<LiveSkin> live_skin_;
    const PoseSampler* review_marker_sampler_ = nullptr;
    std::optional<std::size_t> review_marker_record_;
    HeadMarkers review_markers_{};
    std::size_t initial_view_;
    bool automatic_camera_;
};
} // namespace boarder
