#include "ride_music.hpp"

#include <QSettings>

#include <algorithm>
#include <cmath>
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
    } catch (const std::runtime_error& error) {
        std::cerr << "Cannot load race music: " << error.what() << '\n';
        return;
    }

    // G 10125d50 seeds on entry. Keep these draws separate from the simulation.
    RideMusicOrder order(songs_, halfpipe, static_cast<std::uint32_t>(std::time(nullptr)));
    tracks_.swap(order.tracks);
    has_tracks_ = std::ranges::any_of(tracks_, [](const auto* song) { return !song->key.empty(); });
    if (halfpipe) {
        if (!order.pipes.empty()) play(*order.pipes[counters_.halfpipe++ % order.pipes.size()]);
    } else {
        change(1);
    }
}

void RideMusic::change(int direction) {
    // Both buttons use slopes, even in the pipe. G 10108040 subtracts two
    // from the next index with 32-bit wrap *before* taking the remainder.
    if (tracks_.empty() || !direction) return;
    if (direction < 0) counters_.tracks -= 2;
    play(*tracks_[counters_.tracks++ % tracks_.size()]);
}

void RideMusic::play(const SoundEntry& entry) {
    playback_.reset();
    if (entry.key.empty()) return;
    current_ = entry.key;
    // HMG_Sound 10003a08 converts stream gain to one of 65 levels at start.
    volume_ = static_cast<float>(std::trunc(double(master_) * entry.volume * 64)) / 64.f;
    try {
        const auto& file = custom_ ? custom_->require(current_) : game_.require(current_);
        playback_.emplace(file, SoundGroup::music, entry.music_rate);
    } catch (const std::runtime_error& error) {
        std::cerr << "Cannot play " << current_ << ": " << error.what() << '\n';
        return;
    }
    update();
}

void RideMusic::update() {
    if (!playback_) return;
    try {
        // G 10107fd0 opens a looping stream, not an auto-advancing playlist.
        if (playback_->update(volume_, true)) return;
    } catch (const std::runtime_error& error) {
        std::cerr << "Cannot stream " << current_ << ": " << error.what() << '\n';
    }
    playback_.reset();
}
} // namespace boarder
