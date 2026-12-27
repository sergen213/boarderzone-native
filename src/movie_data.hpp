#pragma once

#include <chrono>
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

// Sequential decoding of the stored pictures, independent of menu timing.
class HmsMovie {
    friend class MenuHmsPlayback;
    struct Decoder;
    std::unique_ptr<Decoder> decoder_;
public:
    explicit HmsMovie(const std::filesystem::path& file);
    ~HmsMovie();
    unsigned width() const;
    unsigned height() const;
    unsigned frames() const;
    // Wrap after the last frame. An unchanged frame leaves rgba untouched.
    bool next(std::span<std::uint8_t> rgba);
};

// Menu playback also consumes header and rewind steps that hold the image.
class MenuHmsPlayback {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr auto interval = std::chrono::milliseconds(40);
    enum class Step { waiting, held, changed };

    explicit MenuHmsPlayback(const std::filesystem::path& file) : movie_(file) {}
    unsigned width() const { return movie_.width(); }
    unsigned height() const { return movie_.height(); }
    unsigned frames() const { return movie_.frames(); }
    bool playing() const { return playing_; }
    void play(bool loop, Clock::time_point now);
    void stop();
    Step advance(Clock::time_point now, std::span<std::uint8_t> rgba);

private:
    HmsMovie movie_;
    Clock::time_point last_step_;
    unsigned cursor_ = 0;
    bool header_pending_ = true;
    bool loop_ = true;
    bool started_ = false, playing_ = false;
};
} // namespace boarder
