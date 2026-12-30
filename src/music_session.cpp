#include "music_session.hpp"
#include "music.hpp"
#include "ride_audio.hpp"
#include "world_config.hpp"
#include <QSettings>
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace boarder {
namespace {
constexpr auto session_key = "BZ_MUSIC_POSITION";

bool menu_sound_enabled(const Installation& game) {
    // The host's startup sound switch gates stream creation (US/EU 4343b0).
    // It is not the saved Music volume or Supreme_Game's ride music flag.
    const auto config = game.files().find("data/sound/config.txt");
    if (config == game.files().end()) return true;
    const auto enabled = number(read_settings(config->second), "enable_sound_system", 1);
    if (enabled != 0 && enabled != 1) throw std::runtime_error("Invalid sound flag: enable_sound_system");
    return enabled != 0;
}

struct MusicSession {
    std::string level;
    RideMusicCounters next;
    unsigned sound_phase = 0;
};

MusicSession read_session(const nlohmann::json& music) {
    const auto ordinal = [](const nlohmann::json& value) {
        return value.is_number_unsigned() && value <= std::numeric_limits<std::uint32_t>::max();
    };
    if (!music.contains("level") || !music.at("level").is_string()) return {};
    for (const auto* key : {"tracks", "halfpipe"})
        if (!music.contains(key) || !ordinal(music.at(key))) return {};
    for (const auto* key : {"track_order", "pipe_order"})
        if (!music.contains(key) || !music.at(key).is_array() || !std::ranges::all_of(music.at(key), ordinal))
            return {};

    MusicSession session;
    if (const auto phase = music.find("sound_phase"); phase != music.end()) {
        if (!phase->is_number_integer() || *phase < 0 || *phase >= RideAudioClock::calls_per_dispatch) return {};
        phase->get_to(session.sound_phase);
    }
    music.at("level").get_to(session.level);
    music.at("tracks").get_to(session.next.tracks);
    music.at("halfpipe").get_to(session.next.halfpipe);
    music.at("track_order").get_to(session.next.order.tracks);
    music.at("pipe_order").get_to(session.next.order.pipes);
    return session;
}

MusicSession inherited_session() {
    const char* value = std::getenv(session_key);
    return value ? read_session(nlohmann::json::parse(value, nullptr, false)) : MusicSession{};
}

MusicSession& current() {
    static MusicSession session = inherited_session();
    return session;
}
} // namespace

float effects_gain() {
    const QSettings settings("boarderzone-native", "viewer");
    return std::clamp(settings.value("sound/effects", 50).toInt(), 0, 100) / 100.f;
}

float voices_gain() {
    const QSettings settings("boarderzone-native", "viewer");
    return std::clamp(settings.value("sound/voices", 50).toInt(), 0, 100) / 100.f;
}

float music_gain() {
    const QSettings settings("boarderzone-native", "viewer");
    return std::clamp(settings.value("sound/music", default_music_percent).toInt(), 0, 100) / 100.f;
}

void MenuMusic::set_master(float master) {
    master_ = master;
    // US/EU 4343b0 starts playback at zero gain and resets the fade clock
    // on entry, before the first frame feeds the stream.
    if (playback_ || !menu_sound_enabled(game_)) return;
    try {
        playback_.emplace(game_.require("data/music/menu.adp"), SoundGroup::music);
        playback_->update_installed_music(0);
    } catch (const std::runtime_error&) {
        stop();
        throw;
    }
    started_ = std::chrono::steady_clock::now();
}

void MenuMusic::update() {
    const auto seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started_).count();
    playback_->update_installed_music(menu_music_gain(seconds, master_));
}

RideMusicCounters& music_counters(std::string level) {
    auto& session = current();
    // B/E 425b02 reuses lists only for the same environment, course
    // type, difficulty and daytime. A full reload leaves both cursors.
    if (session.level != level) {
        session.level = std::move(level);
        session.next.order = {};
    }
    return session.next;
}

unsigned ride_sound_phase() { return current().sound_phase; }

void set_ride_sound_phase(unsigned phase) { current().sound_phase = phase; }

nlohmann::json music_position() {
    const auto& [level, next, sound_phase] = current();
    nlohmann::json position = {{"level", level}, {"tracks", next.tracks}, {"halfpipe", next.halfpipe},
                               {"track_order", next.order.tracks}, {"pipe_order", next.order.pipes}};
    if (sound_phase != 0) position["sound_phase"] = sound_phase;
    return position;
}

void remember_music_position(const nlohmann::json& ride) {
    const auto music = ride.find("music");
    if (music == ride.end()) return;
    current() = read_session(*music);
    const auto value = music->dump();
    if (setenv(session_key, value.c_str(), 1)) std::cerr << "Cannot pass music position to the next ride\n";
}

void restore_music_position() {
    current() = inherited_session();
}
} // namespace boarder
