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
    // On regular live ticks, blend from the last course shot into unmodified chase.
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
Settings camera_settings(const Installation& game, bool halfpipe, int selected);
// Stable native IDs put the three chase views first. The original F1/F2
// order starts at the head camera and does not wrap at either end.
std::size_t camera_step(std::size_t selected, std::size_t behind_count, bool has_head, bool nearer);

// Each instance owns its filter history. CPU recovery uses the default
// observer independently of window size, spectator mode and user zoom.
struct LiveCamera {
    std::vector<ChaseCamera> cameras;
    std::optional<FirstPersonCamera> head;
    std::size_t selected, active;
    std::optional<std::size_t> safe;
    bool unsafe_head = false;
    ChasePose pose{};
    ReplayDirector director;
    float fade, cone_depth;
    bool full_race;
    std::optional<CourseShot> shot;

    LiveCamera(const Installation& game, const LiveRide& ride, const std::string& directory,
               int camera = 1, float distance = 1, bool clearance = false, bool full = true);
    bool first_person() const { return !shot && active == cameras.size(); }
    void change_view(std::size_t index);
    void follow(const LiveRide& ride, bool playback = false);
    void reset(const LiveRide& ride, bool spectator);
};
} // namespace boarder
