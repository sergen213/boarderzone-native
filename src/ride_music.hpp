#pragma once

#include "career.hpp"
#include "sound.hpp"

#include <algorithm>
#include <optional>

namespace boarder {
inline constexpr auto ride_music_directory_key = "sound/rideMusicDirectory";
struct RideMusicCounters {
    std::uint32_t tracks = 0, halfpipe = 0;
};

// Both lists borrow the playlist. On slopes only the draw count of the
// unused pipe list matters. Keep the music RNG local to this shuffle.
struct RideMusicOrder {
    std::vector<const SoundEntry*> pipes, tracks;

    RideMusicOrder(std::span<const SoundEntry> songs, bool halfpipe, std::uint32_t seed) {
        for (const auto& entry : songs) {
            if (entry.tracks) tracks.push_back(&entry);
            if (!entry.halfpipe) continue;
            if (halfpipe) pipes.push_back(&entry);
            else career_random(seed);
        }
        // G 101081d3, 10108372: take one remaining entry at a time,
        // preserving the relative order of all the others.
        for (auto* list : {&pipes, &tracks}) {
            for (auto first = list->begin(); first != list->end(); ++first) {
                const auto selected = first + career_random(seed) % (list->end() - first);
                std::rotate(first, selected, selected + 1);
            }
        }
    }
};

// G 10108040 wraps the previous-song subtraction before division. All
// three selectors advance the cursor before 10107fa0 checks enable_music.
inline const SoundEntry* select_ride_song(std::span<const SoundEntry* const> list,
                                         std::uint32_t& next, int direction, bool enabled) {
    if (list.empty() || !direction) return nullptr;
    if (direction < 0) next -= 2;
    const auto position = next++;
    return enabled ? list[position % list.size()] : nullptr;
}

// Keep the installation and session counters alive for the whole ride.
class RideMusic {
public:
    RideMusic(const Installation& game, bool halfpipe, float gain, RideMusicCounters& counters);
    bool can_change() const { return has_tracks_; }
    std::string_view song() const { return playback_ ? current_ : std::string_view{}; }
    void update(); // Continue feeding the song while the ride is paused.
    void change(int direction);
private:
    const Installation& game_;
    std::optional<MusicDirectory> custom_;
    RideMusicCounters custom_counters_;
    RideMusicCounters& counters_;
    std::vector<SoundEntry> songs_;
    std::vector<const SoundEntry*> tracks_;
    bool enabled_ = true, has_tracks_ = false;
    float master_, volume_ = 0;
    std::string_view current_;
    std::optional<SoundPlayback> playback_;

    void play(const SoundEntry& entry);
};
} // namespace boarder
