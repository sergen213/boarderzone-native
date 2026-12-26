#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <nlohmann/json_fwd.hpp>

namespace boarder {
// Inspect the menu HMS or intro AVI layout without decoding media payloads.
nlohmann::json inspect_movie_data(const std::filesystem::path& file);

struct IntroFormat {
    unsigned width, height, frames, frame_us;
    unsigned channels, sample_rate;
    std::uint64_t sample_frames;
};
// Validate both streams and their index before starting a decoder.
IntroFormat intro_format(const std::filesystem::path& file);

// Sequential menu playback. The caller owns the output texture and clock.
class HmsMovie {
    struct Decoder;
    std::unique_ptr<Decoder> decoder_;
public:
    enum class Playback { all_frames, menu };
    explicit HmsMovie(const std::filesystem::path& file, Playback playback = Playback::all_frames);
    ~HmsMovie();
    unsigned width() const;
    unsigned height() const;
    unsigned frames() const;
    // Wrap after the last frame. An unchanged frame leaves rgba untouched.
    bool next(std::span<std::uint8_t> rgba);
};
} // namespace boarder
