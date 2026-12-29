#pragma once
#include "announcer_rules.hpp"
#include "sound.hpp"
#include "trick_speech.hpp"
#include <cstdint>
#include <deque>
#include <optional>
#include <nlohmann/json_fwd.hpp>

namespace boarder {
// Speech uses the simulation clock for triggers and the audio device's clock
// for word boundaries. Neither playback nor its random draws affect judging.
class RideAnnouncer {
public:
    // The ride owns the speech random state and keeps it alive across interruptions.
    RideAnnouncer(const Installation& game, std::string_view phrases, std::string_view samples,
                  std::string_view player_config, std::string_view discipline, float volume, std::uint32_t& random_state);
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
    std::deque<std::string> pending_;
    std::optional<SoundPlayback> current_;
    bool paused_ = false;
    unsigned starts_ = 0, skipped_ = 0, interruptions_ = 0, last_tick_ = 0;
    std::string last_rule_, last_clip_;
    void queue(std::string_view rule, unsigned tick);
    void discard_failed_clip(const char* error);
};
} // namespace boarder
