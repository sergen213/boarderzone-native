#pragma once
#include "ride_music.hpp"
#include <nlohmann/json_fwd.hpp>

namespace boarder {
inline constexpr int default_music_percent = 75;
inline constexpr auto spatial_audio_key = "sound/spatialAudio";
float effects_gain();
float voices_gain();
float music_gain();
// Each GUI event runs in a child. Keep only the two next-song cursors,
// never the shuffled order, in the menu session. Nothing goes into saves.
RideMusicCounters& music_counters();
nlohmann::json music_position();
void remember_music_position(const nlohmann::json& ride);
} // namespace boarder
