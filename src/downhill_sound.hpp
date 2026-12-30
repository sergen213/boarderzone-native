#pragma once

#include <glm/vec3.hpp>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>

namespace boarder {
class Installation;
struct LiveFrame;
struct CourseGate;
struct RideAudioUpdate;
struct RideSoundEvent;

struct RideListener {
    glm::vec3 eye, forward, rider;
    glm::vec3 velocity{}; // Published rider velocity, not camera displacement.
    bool chase = true;
};

struct WindGains {
    float hum = 0, whistle = 0;
};

// Keep the installation alive for lazy sample loading.
class DownhillSound {
public:
    using Milliseconds = std::uint64_t (*)(); // Monotonic; defaults to SDL time.
    explicit DownhillSound(const Installation& game, Milliseconds clock = nullptr,
                           float player_attenuation_floor = 0.04f, std::size_t riders = 1);
    ~DownhillSound();
    // The next effect volume update uses this master; rider speech is independent.
    void set_effects_gain(float gain);
    // Publish the listener every tick and reposition its rider on dispatch.
    // Hits started between dispatches use the current listener immediately.
    void update_listener(const RideListener& view, bool dispatch);
    const glm::vec3& listener_eye() const; // Requires a published spatial listener.
    // Call after selected riders have requested their channels. Follow
    // playing stationary cues and stop those leaving range without rearming.
    void finish_spatial_dispatch();
    // Slot zero belongs to the listener's rider. All slots share one device,
    // sample cache, gate set and scenery cooldowns, but never voice handles.
    void position_rider(std::size_t slot, glm::vec3 position, glm::vec3 velocity);
    void deactivate_rider(std::size_t slot);
    // Selected rider dispatches only. Returns the number of one-shots started.
    unsigned update(const RideAudioUpdate& update, std::size_t slot = 0);
    struct MaterialPlayback {
        unsigned effects;
        bool line;
    };
    // A material reaction and its rider line share the same sample pool.
    MaterialPlayback update_material(const RideAudioUpdate& update, const RideSoundEvent& line,
                                     float voices_gain, std::size_t slot = 0);
    // A field's captured material line starts at its pre-movement pose
    // without updating the presentation's board sounds or dispatch clock.
    bool material_voice(const RideSoundEvent& line, float voices_gain, std::size_t slot, glm::vec3 velocity);
    // Independent one-shots. Each placed object has its own two-second timer;
    // a new rider line replaces only the previous line.
     bool collision(const RideSoundEvent& event);
     bool gate(std::size_t index, glm::vec3 position);
     // Outside the observer dispatch, a spatial line advances silently
     // until position_rider publishes the next selected pose.
     bool rider_voice(const RideSoundEvent& event, float voices_gain = 1, std::size_t slot = 0);
    // Once per completed simulation step. Each gate object has its own
    // zero-based crossing tick and retrigger timer. Returns voices started.
    unsigned update_race(const LiveFrame& frame, std::span<const int> gate_ticks, std::span<const CourseGate> gates);
    void stop_board();  // At the crossing. Keep speech, wind and gates.
    void stop_rider();  // Also stop speech and restore the flat mix.
    void stop_motion(); // Stop board and wind without cutting off speech or the finish beep.
    bool has_wind() const;
    // Every enabled simulation tick, using the completed eye before camera advance.
    // Only observer mode 1 selects camera_mode. Missing wind resources return silence.
    WindGains update_wind(glm::vec3 eye, double surface_height, bool camera_mode = false);
    void update_output();            // Once per frame, even when simulation is paused.
    void pause(bool paused);         // Solo pause stops the sample clock too.
    void pause_network(bool paused); // Freeze wind gains, but leave its loops running.
    // Reset race voices without restarting course wind. Zero keeps the current roster.
    void restart_round(std::size_t riders = 0);
    void reset();                    // Reset the voices and restart wind silently without changing pause state.
    std::uint32_t device() const; // Borrowed SDL logical device for postmix monitoring.
    std::string_view output_warning() const;

private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace boarder
