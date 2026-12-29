#pragma once

#include "cue_sheet.hpp"

#include <filesystem>
#include <vector>

namespace boarder {
struct CdSong {
    unsigned number;
    std::filesystem::path file;
    CueRange range;
};

// Resolve the audio tracks in disc order from an absolute CUE sheet and its sibling BINs.
std::vector<CdSong> read_cd_audio(const std::filesystem::path& sheet);
} // namespace boarder
