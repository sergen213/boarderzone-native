#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <span>
#include <sys/types.h>

namespace boarder {
class IntroDecoder {
public:
    enum class Stream { video, audio };
    IntroDecoder(const std::filesystem::path& file, Stream stream);
    ~IntroDecoder();
    IntroDecoder(const IntroDecoder&) = delete;
    IntroDecoder& operator=(const IntroDecoder&) = delete;

    // One reader thread. Fill with packed BGRA or interleaved signed 16-bit LE PCM.
    // A short read marks EOF; cancellation returns zero without marking success.
    std::size_t read(std::span<std::uint8_t> bytes);
    bool finished() const { return finished_; }
    // Safe to call from the UI thread. Join the reader before destruction.
    void cancel() noexcept;

private:
    int output_;
    pid_t pid_;
    std::mutex process_mutex_;
    bool cancelled_ = false;
    std::atomic_bool finished_ = false;
};
} // namespace boarder
