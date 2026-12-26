#pragma once
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>

namespace boarder {
class ReplayVideo {
public:
    ReplayVideo(const std::filesystem::path& output, int width, int height, int fps);
    ~ReplayVideo();
    ReplayVideo(const ReplayVideo&) = delete;
    ReplayVideo& operator=(const ReplayVideo&) = delete;

    // One tightly packed, top-to-bottom RGBA8 frame. The caller can reuse it on return.
    void write(std::span<const std::uint8_t> rgba);
    // Publish the new .mkv only on success. Destruction without finish cancels the export.
    void finish();
private:
    struct Encoder;
    std::unique_ptr<Encoder> encoder_;
};
} // namespace boarder
