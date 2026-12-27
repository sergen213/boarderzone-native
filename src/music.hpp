#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <span>

namespace boarder {
class Installation;

// Data/Sound_Config.txt controls ride music, not the menu or sound browser.
bool ride_music_enabled(const Installation& game);

class MusicTrack {
public:
    explicit MusicTrack(const std::filesystem::path& path, int rate_override = 0);
    const int rate;
    static constexpr int channels = 2;

    // The returned span is valid until the next call. Empty means EOF.
    std::span<const std::int16_t> next();
    void rewind();
private:
    static constexpr std::size_t block_size = 1024;
    static constexpr std::size_t header_size = 12;
    const std::uintmax_t size_;
    std::uintmax_t remaining_;
    std::ifstream input_;
    std::array<std::int16_t, channels * (block_size - header_size)> pcm_;
};

// Decode the whole ADP file without opening an audio device.
nlohmann::json inspect_music(const std::filesystem::path& path);

// Stream one pass to the default SDL playback device and wait for the end.
void play_music(const std::filesystem::path& path);
} // namespace boarder
