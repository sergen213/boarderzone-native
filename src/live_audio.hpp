#pragma once
#include "downhill_sound.hpp"
#include "ride_audio.hpp"

namespace boarder {
class LiveRide;
struct LiveCamera;
class RaceField;
class NetworkField;

// One camera clock and one output device per race. Rides and their field
// outlive the observer. Local rider first, then opponents in starting lanes.
class LiveAudio {
    struct Actor {
        LiveRide& ride;
        unsigned lane;
        std::optional<RideAudioState> material;
        glm::vec3 indexed_position{};
        unsigned refresh_phase = 0;
        bool selected = false;
    };
    static std::vector<Actor> grid(LiveRide& local, const RaceField* field, const NetworkField* network);
    const NetworkField* network_;
    RideAudioBank bank_;
    RideAudioClock clock_;
    std::vector<Actor> actors_;
    const float voices_level_;
    void reset_actors();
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
              float effects_gain, float voices_gain, bool spatial_audio);
    void reset();
    void step(const LiveCamera& camera, bool runout = false);
};
} // namespace boarder
