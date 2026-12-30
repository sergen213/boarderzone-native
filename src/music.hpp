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

float music_stream_gain(float volume, float master);
float menu_music_gain(double elapsed_seconds, float master);

enum class AdpLayout { mono = 1, stereo = 2 };

class MusicTrack {
public:
    explicit MusicTrack(const std::filesystem::path& path, int rate_override = 0,
                        AdpLayout layout = AdpLayout::stereo);
    const int rate;
    const int channels;

    // A refill can cross block boundaries. Valid until the next call; empty at EOF.
    std::span<const std::int16_t> next();
    void rewind();
    // Continuous stereo menu playback only. At EOF, finish a short final
    // block from the file prefix if the next block boundary is known.
    // Otherwise restart as for rewind().
    void wrap_menu();
    std::size_t blocks_read() const { return blocks_read_; }
private:
    struct Channel {
        int predictor = 0;
        int index = 0;

        void reset(const std::uint8_t* state);
        std::int16_t decode(int code, int underflow);
    };

    void start_block();
    std::size_t header_size() const { return 6 + 3 * static_cast<std::size_t>(channels); }

    static constexpr std::size_t stereo_header_size = 12;
    // One standard stereo block's worth of bytes. A byte decodes to two samples in either layout.
    static constexpr std::size_t refill_bytes = 1024 - stereo_header_size;
    const std::uintmax_t size_;
    std::uintmax_t remaining_;
    std::ifstream input_;
    std::size_t blocks_read_ = 0;
    std::size_t payload_remaining_ = 0;
    std::size_t first_block_length_ = 0;
    bool resume_at_second_block_ = false;
    Channel left_, right_;
    std::array<std::int16_t, 2 * refill_bytes> pcm_;
};

// Decode the whole ADP file without opening an audio device.
nlohmann::json inspect_music(const std::filesystem::path& path);

// Stream one pass to the default SDL playback device and wait for the end.
void play_music(const std::filesystem::path& path);
} // namespace boarder
