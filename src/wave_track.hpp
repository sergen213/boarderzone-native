#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <span>

namespace boarder::detail {
// Stream plain PCM without loading an entire song into memory.
class WaveTrack {
    std::ifstream input_;
    std::uint32_t start_ = 0, length_ = 0, remaining_ = 0;
    std::size_t sample_bytes_ = 0;
    std::array<std::int16_t, 4096> pcm_;

    void read(void* output, std::size_t bytes);
    template<class T> T little();

public:
    int rate = 0, channels = 0;

    explicit WaveTrack(const std::filesystem::path& file);
    void rewind();
    std::span<const std::int16_t> next();
};
} // namespace boarder::detail
