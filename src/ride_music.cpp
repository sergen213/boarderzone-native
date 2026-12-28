#include "ride_music.hpp"
#include "music.hpp"

#include <QSettings>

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

RideMusic::RideMusic(const Installation& game, bool halfpipe, float gain, RideMusicCounters& counters)
    : game_(game), custom_(custom_music()), counters_(custom_ ? custom_counters_ : counters), master_(gain) {
    try {
        songs_ = custom_ ? custom_->playlist() : music_playlist(game, PlaylistUse::race);
        if (!custom_) enabled_ = ride_music_enabled(game);
    } catch (const std::runtime_error& error) {
        std::cerr << "Cannot load race music: " << error.what() << '\n';
        return;
    }

    // G 10125d50 seeds on entry. Keep these draws separate from the simulation.
    RideMusicOrder order(songs_, halfpipe, static_cast<std::uint32_t>(std::time(nullptr)));
    tracks_.swap(order.tracks);
    if (halfpipe) {
        if (const auto* song = select_ride_song(order.pipes, counters_.halfpipe, 1, enabled_)) play(*song);
    } else {
        change(1);
    }
}

void RideMusic::change(int direction) {
    // Both buttons use slopes, even in the pipe.
    if (const auto* song = select_ride_song(tracks_, counters_.tracks, direction, enabled_)) play(*song);
}

void RideMusic::play(const SoundEntry& entry) {
    playback_.reset();
    try {
        if (entry.key.empty()) {
            // The original missing-root path uses this local clip, not another song.
            static const std::string missing_song = "data/snd/error_music.adp";
            const auto& files = game_.files();
            const auto fallback = files.find(missing_song);
            if (fallback == files.end()) return;
            current_ = fallback->first;
            playback_.emplace(fallback->second, AdpLayout::mono, 16000);
        } else {
            current_ = entry.key;
            const auto& file = custom_ ? custom_->require(current_) : game_.require(current_);
            playback_.emplace(file, SoundGroup::music, entry.music_rate);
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
        // G 10107fa0 requests a looping stream, not an auto-advancing playlist.
        if (playback_->update(volume_, true)) return;
    } catch (const std::runtime_error& error) {
        std::cerr << "Cannot stream " << current_ << ": " << error.what() << '\n';
    }
    playback_.reset();
}
} // namespace boarder
