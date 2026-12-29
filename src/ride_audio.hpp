#pragma once
#include "surface.hpp"
#include <nlohmann/json_fwd.hpp>
#include <optional>

namespace boarder {
// One clock shared by all riders. Poll at G 10109d30, not on every paint or
// unconditionally on every simulation step. A dispatch still needs the original
// observer's list of selected sound objects.
class RideAudioClock {
public:
    static constexpr unsigned calls_per_dispatch = 6;
    RideAudioClock() = default;
    explicit RideAudioClock(unsigned phase);
    unsigned phase() const { return enabled_calls_; }
    bool advance(bool sound_enabled);
private:
    unsigned enabled_calls_ = 0;
};

struct RideAudioCue {
    std::string file;
    float volume, frequency, effect;
};

struct RideAudioCues {
    std::string name;
    RideAudioCue riding, canting, jump, landing;
};

struct RideAudioMaterial {
    std::string file;
    std::optional<RideAudioCues> cues; // A missing material still occupies its original ID.
};

struct RideAudioTuning {
    static constexpr char config_file[] = "data/characters/plrsndcnf.txt";
    static RideAudioTuning read(const fs::path& path);

    float riding_speed, riding_cant, riding_response;
    float landing_threshold, landing_scale, landing_minimum, landing_maximum;
    float canting_scale, canting_maximum, canting_response;
    float full_stop_threshold, jump_clearance, attenuation_floor;
};

struct RideAudioBank {
    RideAudioBank(const Installation& game, std::string_view course_config);
    std::string materials_file;
    std::vector<RideAudioMaterial> materials;
    RideAudioTuning tuning;
    static constexpr std::string_view crunch = "data/snd/snow_crunch.au";
    static constexpr std::string_view full_stop = "data/snd/full_stop.au";
};

struct RideAudioInput {
    MaterialBlend tile; // At player position, not the solver's earlier force sample.
    glm::vec3 position, velocity; // Player position at 1.0 and physics +37c.
    float cant; // Controls +28, not the keyboard button.
    bool airborne; // Physics +370.
    std::optional<glm::vec3> board_axis; // G 10085040, [player+a8] +1ec/+1f8/+204.
};

// A request, not proof of playback. The file borrows from the bank. An empty
// file means no source. A loop with start=false only changes its base volume.
struct RideAudioVoice {
    std::string_view file;
    float base_volume = 0;
    float base_rate = 1;
    bool start = false;
};

enum class RideAudioEdge {
    none, jump, below_clearance, unknown_clearance,
    landing, crunch, unknown_previous_velocity
};

// An edge spans successive selected observations, not movement ticks.
class RideAudioContact {
public:
    enum class Transition { steady, takeoff, landing };
    Transition transition(bool airborne) const;
    Transition observe(bool airborne);

    static RideAudioEdge takeoff(const HeightField* terrain, glm::vec3 position,
                                 glm::vec3 velocity, float clearance);
    static std::optional<bool> hard_landing(const HeightField* terrain, glm::vec3 position,
                                            glm::vec3 velocity, const glm::vec3* board_axis,
                                            float threshold);
private:
    bool grounded_ = false;
};

struct RideAudioUpdate {
    unsigned material;
    RideAudioVoice riding, canting, impact, full_stop;
    RideAudioEdge edge = RideAudioEdge::none;
    bool unresolved_full_stop = false;
    bool hard_landing_speech = false; // The board angle can be known before the impact gain.
};

// Per selected rider. Keep the course bank alive and unchanged for the lifetime
// of the state and its outputs. Terrain is needed only for the edge probes.
class RideAudioState {
public:
    explicit RideAudioState(const RideAudioBank& bank) : bank_(bank) {}
    RideAudioState(RideAudioBank&&) = delete;
    // Only this transition needs a projected board axis.
    bool entering_contact(bool airborne) const {
        return contact_.transition(airborne) == RideAudioContact::Transition::landing;
    }
    RideAudioUpdate update(const RideAudioInput& input, const HeightField* terrain);
    // Stop this rider's mixer voices separately when leaving the observer list.
    // A stopped loop keeps its sample key and cannot restart until the key changes.
    void deactivate();
private:
    struct Loop {
        const RideAudioCue* binding = nullptr;
        float gain = 0;
        bool started = false;
    };
    const RideAudioBank& bank_;
    Loop riding_, canting_;
    const RideAudioCue *jump_ = nullptr, *landing_ = nullptr;
    RideAudioContact contact_;
    std::optional<float> previous_vertical_velocity_;
};

nlohmann::json inspect_ride_audio(const Installation& game, std::string_view course_config);
} // namespace boarder
