#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace boarder {
inline constexpr std::size_t cue_sheet_limit = 64 * 1024;

struct CueRange {
    std::uint64_t offset;       // First selected frame in the BIN, in bytes.
    std::uint64_t size;         // Bytes of complete input frames.
    std::uint64_t logical_size; // Bytes of ISO payload or PCM.
};

class CueTrack {
public:
    std::string filename;
    std::size_t frame_size = 0;
    CueRange range(std::uint64_t file_size) const;
    // Validate a whole input frame and locate its 2048-byte payload.
    std::size_t payload_offset(std::span<const std::byte> frame) const;
private:
    friend CueTrack parse_cue_sheet(std::string_view text);
    CueTrack() = default;
    std::byte mode_{};
    std::uint64_t first_frame_ = 0;
    std::optional<std::uint64_t> end_frame_;
    std::uint64_t last_index_ = 0; // Includes any trailing audio in the same file.
};

// Accept one data track and optional audio in sibling BINARY files.
// Invalid sheets, ranges and frames throw std::runtime_error.
CueTrack parse_cue_sheet(std::string_view text);

struct CueAudioTrack {
    unsigned number;
    std::string filename;
    CueRange range(std::uint64_t file_size) const;
private:
    friend std::vector<CueAudioTrack> parse_audio_cue_sheet(std::string_view text);
    CueAudioTrack() = default;
    std::uint64_t first_frame_ = 0;
    std::optional<std::uint64_t> end_frame_;
    std::uint64_t last_index_ = 0;
};

// Return stereo PCM tracks in disc order. A sheet without audio is invalid for playback.
std::vector<CueAudioTrack> parse_audio_cue_sheet(std::string_view text);
} // namespace boarder
