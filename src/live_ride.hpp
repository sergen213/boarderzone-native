#pragma once
#include "movement.hpp"
#include "pose.hpp"
#include "race_timing.hpp"
#include "ride_audio.hpp"
#include "ride_sound_event.hpp"
#include "ride_sweep.hpp"
#include "trick_judge.hpp"
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace boarder {
struct RivalFrame;
struct BoardFrame;
struct TrickSpeech;
struct RivalCommand;
struct RideSpawn;
struct RideTrack;
struct ReviewRecording;
class SnowField;
class JudgedRide;
class RideAnnouncer;
enum class PipePlayback;

// A cold entry fills the weather box before placing scenery. A retained
// track already owns the placed scenery and needs neither seed nor fill.
struct RideLoad {
    std::uint32_t seed = 1;
    std::optional<SnowField>* origin = nullptr;
    bool championship_practice = false;
    std::shared_ptr<const RideTrack> retained{};
};

class RaceField;
class LiveAudio;
class RemoteRider;
class RouteRecorder;
class MaterialMap;

struct RideVibration {
    float amplitude = 0, frequency = 0;
};
RideVibration ground_ride_vibration(float speed, float previous_steering, unsigned draw);

// Requests in gameplay callback order; only the audio observer arms capture.
struct RideSoundCapture {
    enum class Kind { material_speech, speech, impact, gate };
    struct Cue {
        Kind kind;
        std::size_t slot; // Rider sound slot for speech.
        // A gate uses source as its index; material speech keeps the pose
        // from the dispatch in position and material_speaker_velocity.
        RideSoundEvent event;
        glm::vec3 material_speaker_velocity{};
    };
    std::vector<Cue> cues;
    bool enabled = false;
};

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
    // A finish signal is independent of whether the time qualifies for a result.
    bool crossed_finish() const {
        return phase == RacePhase::finished || phase == RacePhase::missed_checkpoint;
    }
    // G 10094b68..10094bf7: a finish signal counts even with a missed gate.
    bool ahead_of(float local_z) const {
        return crossed_finish() || position.z > local_z;
    }
};

class LiveRide {
public:
    LiveRide(const Installation& game, std::string_view course, std::string_view player,
             std::string_view board, std::string_view weather, bool record_replay = false,
             RaceDistance distance = RaceDistance::Full, bool goofy = false, RideLoad load = {});
    ~LiveRide();
    LiveRide(const LiveRide&) = delete;
    LiveRide& operator=(const LiveRide&) = delete;
    std::shared_ptr<const RideTrack> retain_track() const;
    const LiveFrame& frame() const;
    // Live HUD slots can change after a missed finish; frame().results cannot.
    std::span<const float> timer_results() const;
    // Presentation keeps stepping through live runout after the result tick freezes.
    unsigned scene_tick() const;
    // Per authored gate, not per scoring stage. Alternate gates have separate audio timers.
    std::span<const int> gate_ticks() const;
    std::span<const CourseGate> gates() const;
    // Physics +37c stays at zero until release, unlike the launch velocity.
    glm::vec3 published_velocity() const;
    unsigned recovery_count() const;
    const HeightField& terrain() const;
    std::uint32_t placement_seed() const;
    std::uint32_t seed_after_placement() const;
    bool uses_halfpipe() const;
    // Apply a recording's forecast rules once, before the first movement.
    void configure_pipe_playback(PipePlayback playback);
    const MaterialMap& material_map() const;
    GhostTiming measure_ghost(const Trajectory& replay) const;
    std::optional<GhostTiming> measure_numbered_ghost(const Trajectory& replay) const;
    void save_replay(const fs::path& file, std::string_view rider) const;
    void save_ghost(const fs::path& file, std::string_view rider) const;
    // Arm before the first update. The captured poses stay valid until retry.
    void enable_review();
    const ReviewRecording& review() const;
    // The recorder must outlive the ride. Restart leaves it attached.
    void record_route(RouteRecorder& recorder);
    std::array<float, 3> scored_times() const;
    // Solo host row at results time, including checkpoint posts during runout.
    std::array<float, 3> posted_times() const;
    PoseSampler& sampler();
    const PoseSampler& sampler() const;
    const BoardConfig& board_config() const;
    const BoardFrame& physics_board() const;
    // Last raw helper refresh, not the current terrain-adjusted display pose.
    const ReplayAnimation& foot_animation() const;
    struct HelperPose {
        const ReplayAnimation& raw;
        unsigned placement, phase; // Phase after this actor pass, held during countdown.
        static unsigned next_phase(unsigned phase, bool hidden) {
            return phase + 1 >= (hidden ? 10u : 4u) ? 0 : phase + 1;
        }
    };
    HelperPose helper_pose() const;
    HeadMarkers head_markers(const ReplayAnimation& helpers) const;
    // The geometry endpoint uses the latest captured origin (or physics
    // before any capture) and the previous physics orientation.
    glm::vec3 geometry_position() const;
    glm::mat3 camera_rotation() const;
    RiderPose pose(std::optional<unsigned> level = 0);
    // Live painting takes placement and leg corrections from the prior capture,
    // but samples the latest clip and stance. First capture uses latest twice.
    glm::vec3 draw_origin() const;
    RiderPose draw_pose(std::optional<unsigned> level = 0);
    RideAudioInput audio_input() const;
    // Latest released local tick, before the movement and steering update.
    RideVibration vibration() const;
    RideAudioInput remote_audio_input(const RemoteRider& remote, unsigned observer) const;
    // Remote actors produce material reactions, not local control speech.
    void enable_rider_voice(const Installation& game, std::string_view player, bool material_only = false);
    // Single-player field speakers borrow the human's gameplay stream.
    void begin_field_voice(const Installation& game, std::string_view player, std::uint32_t& seed,
                           SpeechClock clock = SpeechClock::steady);
    void end_field_voice();
    bool uses_simulated_voice() const;
    void field_material_voice(const RideAudioUpdate& update);
    std::string_view weather() const;
    std::uint32_t& speech_seed(); // Shared with the event announcer, independent of physics.
    void set_time_attack_target(float finish_seconds);
    RideSoundEvent collision_sound() const;
    // Only the last actual fixed update; no rider, terrain or overlap-only events.
    const std::optional<TreeImpact>& tree_impact() const;
    RideSoundEvent rider_voice() const;
    RideSoundEvent material_voice(const RideAudioUpdate& update);
    std::span<const TrickSpeech> speech() const;
    float prompt_seconds() const;
    std::string_view trick_caption() const;
    void step(RideActions actions, bool return_to_track = false);
    // Continue moving and observing tricks between finish and review.
    // A book ghost may retain this runout; standalone export ends at the crossing.
    void ride_out(RideActions actions, std::array<float, 3>* standings = nullptr, bool record_ghost_runout = false,
                  bool return_to_track = false);
    void restart();
    nlohmann::json report() const;
private:
    friend class RaceField;
    friend class JudgedRide;
    friend class NetworkField;
    friend class LiveAudio;
    void save_recording(const fs::path& file, std::string_view rider, bool include_runout) const;
    // A rider without a sound slot reports only a real shared-start crossing.
    void capture_sound(RideSoundCapture* capture, std::optional<std::size_t> slot);
    LiveRide(const Installation& game, const LiveRide& course_owner, std::string_view player,
             std::string_view board, const RideSpawn& spawn, unsigned slot, bool goofy = false);
    void line_up(const RideSpawn& spawn, unsigned slot);
    glm::vec3 finish_point() const;
    RivalFrame snapshot() const;
    nlohmann::json race_status() const;
    void set_reference_speed(float speed);
    std::uint32_t& simulation_seed();
    bool judged_tricks() const;
    RideAnnouncer* begin_announcer(const Installation& game, std::string_view course,
                                   std::string_view character, bool exhibition);
    ReviewRecording* review_sink();
    void drive(const RivalCommand& command, std::uint32_t& seed,
               std::span<ReviewRecording* const> review_grid, bool projecting, std::array<float, 3>& standings);
    void end_unfinished_race();
    void move(RideActions actions, bool return_to_track, bool leads_field = false,
              std::span<ReviewRecording* const> review_grid = {}, std::array<float, 3>* standings = nullptr);
    void collide_with(LiveRide& other);
    void send_snapshot(RemoteRider& remote, unsigned tick);
    void collide_with(const RemoteRider& remote, unsigned lane);
    void project_runout(const std::function<void()>& advance_field);
    bool started() const;
    void start_clock(unsigned tick);
    void end_tick(bool shared_start);
    struct Data;
    std::unique_ptr<Data> data_;
};
} // namespace boarder
