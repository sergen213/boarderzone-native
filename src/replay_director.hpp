#pragma once
#include "follow_camera.hpp"
#include <optional>

namespace boarder {
struct LiveFrame;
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
    // Capture the displayed pose before a cut, including any fade already in progress.
    void begin_transition(glm::vec3 position, ChasePose previous, float seconds);
    // Blend into the new chase pose without feeding the blend back into its filters.
    ChasePose transition(glm::vec3 position, ChasePose chase);
    float speed() const; // Recording samples to advance on the next update.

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
};
CameraSettings camera_order(Settings entries, bool include_head = true);
CameraSettings camera_settings(const Installation& game, bool halfpipe, int selected, bool include_head);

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

    LiveCamera(const Installation& game, const LiveRide& ride, const std::string& directory,
               int camera = 1, float distance = 1, bool clearance = false, bool full = true);
    bool first_person() const { return !shot && active == cameras.size(); }
    std::size_t step_view(bool nearer) const { return nearer ? views[selected].nearer : views[selected].farther; }
    void change_view(std::size_t index);
    void follow(const LiveRide& ride, bool playback = false);
    void reset(const LiveRide& ride, bool spectator);

private:
    void reset_view(std::size_t index);
};
} // namespace boarder
