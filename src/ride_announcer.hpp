#pragma once
#include "announcer_rules.hpp"
#include "sound.hpp"
#include "trick_speech.hpp"
#include <cstdint>
#include <deque>
#include <optional>
#include <unordered_map>
#include <nlohmann/json_fwd.hpp>

namespace boarder {
std::string_view trick_discipline(bool big_air, std::string_view directory);
class RideAnnouncer {
public:
    // Judged rides share the simulation's random stream, so device timing
    // must never decide whether an idle-only request is accepted.
    enum class Clock { device, simulation };
    // The ride owns the speech random state and keeps it alive across interruptions.
    RideAnnouncer(const Installation& game, std::string_view phrases, std::string_view samples,
                  std::string_view player_config, std::string_view discipline, float volume,
                  std::uint32_t& random_state, Clock clock = Clock::device);
    void enable_playback(float volume);
    enum class Introduction { event_and_rider, rider_only };
    void introduce(Introduction opening);
    void submit(std::span<const TrickSpeech> requests, unsigned tick);
    void stop();
    void pause(bool paused);
    void update(); // Called once per course cycle, before that cycle's requests.
    nlohmann::json report() const;
private:
    const Installation& game_;
    AnnouncerRules rules_;
    std::string discipline_;
    float gain_;
    std::uint32_t& random_state_;
    Clock clock_;
    unsigned ticks_left_ = 0;
    std::unordered_map<std::string, unsigned> durations_;
    std::deque<std::string> pending_;
    std::optional<SoundPlayback> current_;
    bool paused_ = false;
    unsigned starts_ = 0, skipped_ = 0, interruptions_ = 0, last_tick_ = 0;
    std::string last_rule_, last_clip_;
    bool busy() const;
    unsigned duration_ticks(const std::string& key, const fs::path& file);
    void queue(std::string_view rule, unsigned tick);
    void discard_failed_clip(const char* error);
};
} // namespace boarder
