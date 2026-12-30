#pragma once
#include "downhill_sound.hpp"
#include "live_ride.hpp"
#include "sound_residents.hpp"
#include <span>

namespace boarder {
struct LiveCamera;
struct ReviewFrame;
class RaceField;
class NetworkField;
class RemoteRider;

// Playback owns the current segment and cached board, including a held tail.
// A timed opponent has no live controls, speech or course callbacks.
struct TimedSoundSource {
    const Trajectory& path;
    const PoseSampler& sampler;
    const ReplayPair& pair;
    const RecordedRig& rig;
};

// Pair pre-move board effects with speech decided by the simulation, in
// observer order, without rolling for another line on the output side.
class CapturedMaterialMix {
public:
    struct Result {
        unsigned effects = 0, lines = 0;
        std::string_view last_line;
    };

    explicit CapturedMaterialMix(std::size_t riders);
    void queue(std::size_t slot, const RideAudioUpdate& board);
    Result play(DownhillSound& sound, std::span<RideSoundCapture::Cue> cues, float voices_gain);
    void clear();

private:
    struct Rider {
        RideAudioUpdate board{};
        RideSoundCapture::Cue* line = nullptr;
        bool queued = false;
    };
    std::vector<Rider> riders_;
    std::vector<std::size_t> order_;
};

// One camera clock and one output device per race. Mixer slots stay fixed:
// local rider first, then opponents in lane or playback order. Query order is separate.
class LiveAudio {
    enum class Selection { outside, selected, departing };
    struct Actor {
        LiveRide* ride; // Null for timed playback slots.
        unsigned lane;
        std::optional<RideAudioState> material;
        unsigned index_phase = 0;
        Selection selection = Selection::outside;
    };
    static std::vector<Actor> grid(LiveRide& local, const RaceField* field, const NetworkField* network,
                                   std::size_t timed);
    const RaceField* field_;
    const NetworkField* network_;
    RideAudioBank bank_;
    RideAudioClock clock_;
    std::span<const TimedSoundSource> ghosts_;
    std::vector<Actor> actors_;
    SoundResidents residents_;
    std::vector<std::size_t> previous_selection_;
    const float voices_level_;
    const glm::vec2 inverse_terrain_extent_;
    RideSoundCapture capture_;
    std::optional<CapturedMaterialMix> material_mix_;
    std::optional<std::span<const std::size_t>> pending_dispatch_;
    bool shared_start_ = false;
    void bind_capture(RideSoundCapture* capture);
    void reset_actors();
    void observe_actors(const LiveCamera& camera, bool runout, unsigned disconnected,
                        std::span<const ReviewFrame* const> review);
    void finish_dispatch(std::span<const std::size_t> candidates);
    RideAudioInput recorded_input(const Actor& actor, const ReviewFrame* frame) const;
    void refresh_ghosts();
    void review_listener(const LiveCamera& camera, const ReviewFrame& local);
    void refresh_index(std::size_t slot, glm::vec3 position);
    const RemoteRider* ready_remote(const Actor& actor) const;
    void speak(std::size_t slot, const RideSoundEvent& line);
    void deselect(std::size_t slot);

public:
    DownhillSound sound;
    const float effects_level;
    const bool spatial;
    unsigned dispatches = 0, effects = 0, wind_ticks = 0, gate_beeps = 0, collisions = 0, rider_lines = 0;
    unsigned rival_dispatches = 0;
    std::string_view last_collision, last_voice;
    WindGains wind;

    LiveAudio(const Installation& game, std::string_view config, LiveRide& local,
              std::string_view character, const RaceField* field, const NetworkField* network,
              float effects_gain, float voices_gain, bool spatial_audio,
              DownhillSound::Milliseconds milliseconds = nullptr, std::span<const TimedSoundSource> ghosts = {});
    ~LiveAudio();
    void set_sound_phase(unsigned phase);
    // Borrow the views until reset or destruction. Detach before replacing
    // their storage, then reset with the new roster before the next tick.
    void detach_ghosts() { ghosts_ = {}; }
    void reset(std::span<const TimedSoundSource> ghosts = {});
    // Observe the completed camera and riders before moving. For network
    // ticks, exclude seats disconnected by the input about to be applied.
    void observe(const LiveCamera& camera, bool runout = false, unsigned disconnected = 0);
    void step(bool runout = false); // Consume movement events and refresh the index.

    // Views are borrowed for the call: local rider first, then active rivals
    // by lane, never timed opponents. Only a cold entry rebuilds the material sources. A warm rewind
    // keeps them and uses the usual post-update spatial publication.
    void begin_review(const LiveCamera& camera, std::span<const ReviewFrame* const> frames);
    void observe_review(const LiveCamera& camera, std::span<const ReviewFrame* const> frames);
    void step_review(const LiveCamera& camera, std::span<const ReviewFrame* const> frames);
};
} // namespace boarder
