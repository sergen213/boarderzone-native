#include "ride_music.hpp"
#include "career.hpp"
#include "music.hpp"

#include <QSettings>

#include <algorithm>
#include <ctime>
#include <iostream>
#include <stdexcept>

namespace boarder {
namespace {
std::optional<MusicDirectory> custom_music() {
    const QSettings settings("boarderzone-native", "viewer");
    const auto directory = settings.value(ride_music_directory_key).toString();
    if (directory.isEmpty()) return {};
    try {
        MusicDirectory music(directory.toStdString());
        if (music.skipped()) std::cerr << "Skipped " << music.skipped() << " invalid custom music files\n";
        return music;
    } catch (const std::runtime_error& error) {
        std::cerr << "Using original ride music: " << error.what() << '\n';
        return {};
    }
}
} // namespace

void RideMusicOrder::reshuffle(std::span<const SoundEntry> songs, std::uint32_t seed) {
    std::vector<bool> seen;
    const auto shuffle = [&](std::vector<std::size_t>& list, bool SoundEntry::*member) {
        const auto count = static_cast<std::size_t>(std::ranges::count(songs, true, member));
        if (!count) {
            list.clear();
            return;
        }

        // A transferred order must still contain each configured member exactly once.
        bool retained = false;
        if (list.size() == count) {
            seen.assign(songs.size(), false);
            retained = std::ranges::all_of(list, [&](std::size_t index) {
                if (index >= songs.size() || !(songs[index].*member) || seen[index]) return false;
                seen[index] = true;
                return true;
            });
        }
        if (!retained) {
            list.clear();
            list.reserve(count);
            for (std::size_t index = 0; index < songs.size(); ++index)
                if (songs[index].*member) list.push_back(index);
        }

        // Take one remaining entry at a time, preserving the other entries' order.
        for (auto first = list.begin(); first != list.end(); ++first) {
            const auto selected = first + career_random(seed) % (list.end() - first);
            std::rotate(first, selected, selected + 1);
        }
    };
    // US 10108090 / EU 10107ff0: draw for the Halfpipe list first on every course.
    shuffle(pipes, &SoundEntry::halfpipe);
    shuffle(tracks, &SoundEntry::tracks);
}

RideMusic::RideMusic(const Installation& game, bool halfpipe, float gain, RideMusicCounters& counters,
                     std::optional<ChampionshipMusic> championship)
    : game_(game), custom_(custom_music()), counters_(custom_ ? custom_counters_ : counters), master_(gain) {
    try {
        enabled_ = ride_music_enabled(game);
        if (custom_) songs_ = custom_->playlist();
        else if (championship) songs_ = std::move(championship->songs);
        else songs_ = music_playlist(game, PlaylistUse::race);
    } catch (const std::runtime_error& error) {
        std::cerr << "Cannot load race music: " << error.what() << '\n';
        counters_.order = {};
        return;
    }

    const auto seed = championship && !custom_ ? championship->shuffle_seed
                                              : static_cast<std::uint32_t>(std::time(nullptr));
    counters_.order.reshuffle(songs_, seed);
    if (halfpipe) {
        if (const auto* song = select_ride_song(songs_, counters_.order.pipes, counters_.halfpipe, 1, enabled_))
            play(*song);
    } else {
        change(1);
    }
}

void RideMusic::change(int direction) {
    // Both buttons use slopes, even in the pipe.
    if (const auto* song = select_ride_song(songs_, counters_.order.tracks, counters_.tracks, direction, enabled_))
        play(*song);
}

void RideMusic::play(const SoundEntry& entry) {
    playback_.reset();
    try {
        if (entry.key.empty()) {
            // The original missing-root path uses this local clip, not another song.
            static const std::string missing_song = "data/snd/error_music.adp";
            const auto& files = game_.files();
            const auto fallback = files.find(missing_song);
            const std::string_view name = entry.label;
            std::cerr << "Missing ride music: " << (name.empty() ? "(no filename)" : name)
                      << "; " << missing_song << (fallback == files.end() ? " is also missing\n" : " is the fallback\n");
            if (fallback == files.end()) return;
            current_ = fallback->first;
            playback_.emplace(fallback->second, AdpLayout::mono, 16000);
        } else {
            current_ = entry.key;
            const auto& file = custom_ ? custom_->require(current_) : game_.require(current_);
            playback_.emplace(file, entry);
        }
    } catch (const std::runtime_error& error) {
        std::cerr << "Cannot play " << current_ << ": " << error.what() << '\n';
        return;
    }
    volume_ = music_stream_gain(entry.volume, master_);
    update();
}

void RideMusic::update() {
    if (!playback_) return;
    try {
        // G US 10107fa0 / EU 10107f00 request repeat. HMG_Sound 10007977
        // rewinds the file but keeps the decoder. Custom files start fresh.
        if (custom_ ? playback_->update(volume_, true) : playback_->update_installed_music(volume_)) return;
    } catch (const std::runtime_error& error) {
        std::cerr << "Cannot stream " << current_ << ": " << error.what() << '\n';
    }
    playback_.reset();
}
} // namespace boarder
