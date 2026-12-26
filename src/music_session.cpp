#include "music_session.hpp"
#include <QSettings>
#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <iostream>
#include <nlohmann/json.hpp>

namespace boarder {
namespace {
constexpr auto session_key = "BZ_MUSIC_POSITION";

RideMusicCounters inherited_position() {
    const char* value = std::getenv(session_key);
    if (!value) return {};
    const auto end = value + std::string_view(value).size();
    RideMusicCounters counters;
    const auto tracks = std::from_chars(value, end, counters.tracks);
    if (tracks.ec != std::errc{} || tracks.ptr == end || *tracks.ptr != ':') return {};
    const auto pipe = std::from_chars(tracks.ptr + 1, end, counters.halfpipe);
    if (pipe.ec != std::errc{} || pipe.ptr != end) return {};
    return counters;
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

RideMusicCounters& music_counters() {
    static auto position = inherited_position();
    return position;
}

nlohmann::json music_position() {
    const auto& position = music_counters();
    return {{"tracks", position.tracks}, {"halfpipe", position.halfpipe}};
}

void remember_music_position(const nlohmann::json& ride) {
    const auto music = ride.find("music");
    if (music == ride.end()) return;
    auto& counters = music_counters();
    counters = {music->at("tracks").get<std::uint32_t>(), music->at("halfpipe").get<std::uint32_t>()};
    const auto value = std::to_string(counters.tracks) + ':' + std::to_string(counters.halfpipe);
    if (setenv(session_key, value.c_str(), 1)) std::cerr << "Cannot pass music position to the next ride\n";
}
} // namespace boarder
