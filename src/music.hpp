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

    // A refill can cross block boundaries. Valid until the next call; empty at EOF.
    std::span<const std::int16_t> next();
    void rewind();
    std::size_t blocks_read() const { return blocks_read_; }
private:
    struct Channel {
        int predictor = 0;
        int index = 0;

        void reset(const std::uint8_t* state);
        std::int16_t decode(int code, int underflow);
    };

    void start_block();

    static constexpr std::size_t header_size = 6 + 3 * channels;
    // One standard song block's worth of PCM, independent of the encoded length.
    static constexpr std::size_t refill_frames = 1024 - header_size;
    const std::uintmax_t size_;
    std::uintmax_t remaining_;
    std::ifstream input_;
    std::size_t blocks_read_ = 0;
    std::size_t payload_remaining_ = 0;
    Channel left_, right_;
    std::array<std::int16_t, channels * refill_frames> pcm_;
};

// Decode the whole ADP file without opening an audio device.
nlohmann::json inspect_music(const std::filesystem::path& path);

// Stream one pass to the default SDL playback device and wait for the end.
void play_music(const std::filesystem::path& path);
} // namespace boarder
