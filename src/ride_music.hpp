#pragma once

#include "sound.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace boarder {
inline constexpr auto ride_music_directory_key = "sound/rideMusicDirectory";

// The installed lists feed the race stream even if playback is muted or
// replaced by custom songs. A recorded route seed already includes this step.
struct ChampionshipMusic {
    std::vector<SoundEntry> songs;
    std::uint32_t shuffle_seed;

    std::uint32_t route_seed() const;
};

// Use configuration ordinals, not filenames: missing and repeated songs
// are distinct entries. The same-level relaunch reshuffles both lists.
struct RideMusicOrder {
    std::vector<std::size_t> pipes, tracks;

    void reshuffle(std::span<const SoundEntry> songs, std::uint32_t seed);
};

struct RideMusicCounters {
    std::uint32_t tracks = 0, halfpipe = 0;
    RideMusicOrder order{};
};

// G 10108040 wraps the previous-song subtraction before division. All
// three selectors advance the cursor before 10107fa0 checks enable_music.
inline const SoundEntry* select_ride_song(std::span<const SoundEntry> songs, std::span<const std::size_t> list,
                                         std::uint32_t& next, int direction, bool enabled) {
    if (list.empty() || !direction) return nullptr;
    if (direction < 0) next -= 2;
    const auto position = next++;
    return enabled ? &songs[list[position % list.size()]] : nullptr;
}

// Keep the installation and session counters alive for the whole ride.
class RideMusic {
public:
    RideMusic(const Installation& game, bool halfpipe, float gain, RideMusicCounters& counters,
              std::optional<ChampionshipMusic> championship = {});
    bool can_change() const { return !counters_.order.tracks.empty(); }
    std::string_view song() const { return playback_ ? current_ : std::string_view{}; }
    void update(); // Continue feeding the song while the ride is paused.
    void change(int direction);
private:
    const Installation& game_;
    std::optional<MusicDirectory> custom_;
    RideMusicCounters custom_counters_;
    RideMusicCounters& counters_;
    std::vector<SoundEntry> songs_;
    bool enabled_ = true;
    float master_, volume_ = 0;
    std::string_view current_;
    std::optional<SoundPlayback> playback_;

    void play(const SoundEntry& entry);
};
} // namespace boarder
