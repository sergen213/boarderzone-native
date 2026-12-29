#pragma once

#include "cue_sheet.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>

namespace boarder::detail {
// Stream only the audio sectors selected by the CUE sheet.
class CdTrack {
    static constexpr std::size_t sector_bytes = 2352;
    static constexpr std::size_t block_sectors = 4;
    int descriptor_;
    CueRange range_;
    std::uint64_t position_ = 0;
    std::array<std::int16_t, block_sectors * sector_bytes / sizeof(std::int16_t)> pcm_;

    static int open_image(const std::filesystem::path& file, CueRange range);

public:
    static constexpr int rate = 44100, channels = 2;

    CdTrack(const std::filesystem::path& file, CueRange range);
    ~CdTrack();
    CdTrack(const CdTrack&) = delete;
    CdTrack& operator=(const CdTrack&) = delete;

    void rewind();
    std::span<const std::int16_t> next();
};
} // namespace boarder::detail
