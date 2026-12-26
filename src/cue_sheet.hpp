#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace boarder {
inline constexpr std::size_t cue_sheet_limit = 64 * 1024;

struct CueRange {
    std::uint64_t offset;       // First data frame in the BIN, in bytes.
    std::uint64_t size;         // Bytes of complete input frames.
    std::uint64_t logical_size; // Bytes of ISO payload.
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
} // namespace boarder
