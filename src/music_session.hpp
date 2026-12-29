#pragma once
#include "ride_music.hpp"
#include <chrono>
#include <nlohmann/json_fwd.hpp>
#include <optional>
#include <string>

namespace boarder {
inline constexpr int default_music_percent = 75;
inline constexpr auto spatial_audio_key = "sound/spatialAudio";
float effects_gain();
float voices_gain();
float music_gain();

class MenuMusic {
public:
    explicit MenuMusic(const Installation& game) : game_(game) {}
    explicit operator bool() const { return playback_.has_value(); }
    void set_master(float master);
    void update();
    void stop() { playback_.reset(); }

private:
    const Installation& game_;
    std::optional<SoundPlayback> playback_;
    std::chrono::steady_clock::time_point started_;
    float master_ = 0;
};

// Share next-song cursors and the ride sound phase across rides, and both
// permutations across relaunches of the same course and weather. Nothing goes into saves.
RideMusicCounters& music_counters(std::string level);
unsigned ride_sound_phase();
void set_ride_sound_phase(unsigned phase);
nlohmann::json music_position();
void remember_music_position(const nlohmann::json& ride);
// Discard the failed ride's changes, keeping the last published position.
void restore_music_position();
} // namespace boarder
