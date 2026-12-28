#pragma once
#include "movement.hpp"
#include "pose.hpp"
#include "race_timing.hpp"
#include "ride_audio.hpp"
#include "ride_sound_event.hpp"
#include "trick_judge.hpp"
#include <functional>
#include <memory>
#include <optional>

namespace boarder {
struct RivalFrame;
struct BoardFrame;
struct TrickSpeech;
struct RivalCommand;
struct RideSpawn;
class RaceField;
class RemoteRider;
class MaterialMap;

struct RideVibration {
    float amplitude = 0, frequency = 0;
};
RideVibration ground_ride_vibration(float speed, float previous_steering, unsigned draw);

// One fixed-clock update. Rendering never writes this state.
struct LiveFrame {
    unsigned tick = 0;
    glm::vec3 position{}, velocity{};
    glm::mat3 rotation{1};
    float speed = 0; // metres per second
    float display_y = 0; // Absolute Y in the recorded pose, after leg and fall correction.
    glm::vec3 previous_display_position{};
    bool airborne = true, falling = false;
    bool blink_hidden = false; // opponent recovery, not a removed grid slot
    bool reversed = false;
    bool ready = false, go = false, released = false;
    RacePhase phase = RacePhase::awaiting_start;
    float elapsed = 0;
    float seconds_to_release = 0;
    std::array<float, 3> results{};
    std::optional<TrickScore> score;
    unsigned checkpoints = 0;
    int control_state = 1, animation_state = 1;
    float jump_load = 0, spin_load = 0, flip_load = 0;
    std::array<float, 3> probe_heights{};
    glm::vec3 display_position() const { return {position.x, display_y, position.z}; }
    bool terminal() const { return race_ended(phase); }
    // G 10094b68..10094bf7: a finish signal counts even with a missed gate.
    bool ahead_of(float local_z) const {
        return phase == RacePhase::finished || phase == RacePhase::missed_checkpoint || position.z > local_z;
    }
};

class LiveRide {
public:
    LiveRide(const Installation& game, std::string_view course, std::string_view player,
             std::string_view board, std::string_view weather, bool record_replay = false,
             RaceDistance distance = RaceDistance::Full, bool goofy = false);
    ~LiveRide();
    LiveRide(const LiveRide&) = delete;
    LiveRide& operator=(const LiveRide&) = delete;
    const LiveFrame& frame() const;
    // Per authored gate, not per scoring stage. Alternate gates have separate audio timers.
    std::span<const int> gate_ticks() const;
    std::span<const CourseGate> gates() const;
    // Physics +37c stays at zero until release, unlike the launch velocity.
    glm::vec3 published_velocity() const;
    unsigned recovery_count() const;
    const HeightField& terrain() const;
    bool uses_halfpipe() const;
    const MaterialMap& material_map() const;
    GhostTiming measure_ghost(const Trajectory& replay) const;
    void save_replay(const fs::path& file, std::string_view rider) const;
    std::array<float, 3> scored_times() const;
    const PoseSampler& sampler() const;
    const BoardConfig& board_config() const;
    const BoardFrame& physics_board() const;
    // Last raw helper refresh, not the current terrain-adjusted display pose.
    const ReplayAnimation& foot_animation() const;
    HeadMarkers head_markers() const;
    glm::mat3 camera_rotation() const;
    RiderPose pose(std::optional<unsigned> level = 0);
    RideAudioInput audio_input() const;
    // Latest released local tick, before the movement and steering update.
    RideVibration vibration() const;
    RideAudioInput remote_audio_input(const RemoteRider& remote, unsigned observer) const;
    // Remote actors produce material reactions, not local control speech.
    void enable_rider_voice(const Installation& game, std::string_view player, bool material_only = false);
    void set_time_attack_target(float finish_seconds);
    RideSoundEvent collision_sound() const;
    RideSoundEvent rider_voice() const;
    RideSoundEvent material_voice(const RideAudioUpdate& update);
    std::span<const TrickSpeech> speech() const;
    float prompt_seconds() const;
    std::string_view trick_caption() const;
    void step(RideActions actions, bool return_to_track = false);
    // Continue moving between the finish and replay, without appending
    // samples or changing the result. Snapshot the finish before starting.
    void ride_out(RideActions actions);
    void restart();
    nlohmann::json report() const;
private:
    friend class RaceField;
    friend class NetworkField;
    LiveRide(const Installation& game, const LiveRide& course_owner, std::string_view player,
             std::string_view board, const RideSpawn& spawn, unsigned slot, bool goofy = false);
    void line_up(const RideSpawn& spawn, unsigned slot);
    glm::vec3 finish_point() const;
    glm::vec3 geometry_position() const;
    RivalFrame snapshot() const;
    nlohmann::json race_status() const;
    void set_reference_speed(float speed);
    std::uint32_t& simulation_seed();
    void drive(const RivalCommand& command, std::uint32_t& seed);
    void end_unfinished_race();
    void move(RideActions actions, bool return_to_track, bool leads_field = false);
    void collide_with(LiveRide& other);
    void send_snapshot(RemoteRider& remote, unsigned tick);
    void collide_with(const RemoteRider& remote, unsigned lane);
    void project_runout(const std::function<void()>& advance_field);
    bool started() const;
    void end_tick(bool shared_start);
    struct Data;
    std::unique_ptr<Data> data_;
};
} // namespace boarder
