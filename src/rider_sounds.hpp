#pragma once
#include "ride_sound_event.hpp"
#include <array>
#include <cstdint>
#include <string>

namespace boarder {
class Installation;
struct DownhillResult;
struct HeightField;
struct RideAudioUpdate;
struct RideDispatch;
struct RideDispatchFrame;

// Direct requests, distinct from the state and material transitions below.
enum class RiderLine { out_of_my_way, hit_by_other, victory };

// One speaker per rider. Requests borrow their keys from this object and
// replace the previous voice. Use the same monotonic clock for all requests.
class RiderSounds {
public:
    RiderSounds(const Installation& game, std::string_view player_config, std::uint32_t& speech_seed,
                double now_seconds = 0, SpeechClock clock = SpeechClock::steady);
    void reset(double now_seconds = 0);
    void cancel_fall(); // Controller reset clears fall feedback, not speech timers.

    // After dispatch_ride, before moving the body. Use the display position
    // from two ticks ago and the last published velocity, not live momentum.
    // Selection gates playback, not cooldowns. Feed the next result to accept.
    RideSoundEvent dispatch(const RideDispatchFrame& input, const RideDispatch& control,
                            const glm::vec3& origin, const glm::vec3& published_velocity, float max_load_time,
                            const HeightField& terrain, double now_seconds, bool selected);
    void accept(const DownhillResult& result);
    // Only at the selected rider's material audio update, not every physics tick.
    RideSoundEvent material(const RideAudioUpdate& update, double now_seconds, bool selected);
    RideSoundEvent request(RiderLine line, double now_seconds, bool selected);
private:
    using Variants = std::array<std::string, 3>;
    std::string medium_hit_, hard_hit_, close_call_, medium_jump_, death_scream_, yippee_;
    Variants easy_jump_, hop_, hard_landing_, out_of_my_way_, hit_by_other_, victory_;
    float volume_;
    const float seconds_per_tick_;
    const double ticks_per_second_;
    double last_voice_, last_air_;
    std::uint32_t& seed_;
    int previous_state_;
    bool fall_pending_;

    double elapsed(double now, double last) const;
    bool ordinary_ready(double now);
    unsigned draw(unsigned count);
    RideSoundEvent speak(const std::string& file, bool selected) const;
    RideSoundEvent ordinary(const Variants& variants, double now, bool selected);
};
} // namespace boarder
