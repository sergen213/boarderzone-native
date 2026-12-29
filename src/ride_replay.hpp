#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string_view>
#include <vector>

namespace boarder {
struct LiveFrame;
struct ReplayAnimation;

// One v5 sample per completed 100 Hz update, including the countdown.
class RideReplay {
public:
    void clear() { samples_.clear(); }
    std::size_t size() const { return samples_.size(); }
    // Use the published frame, the pose after leg correction and the control's
    // cant angle (not the keyboard steering). The first sample has tick 1.
    void append(unsigned tick, const LiveFrame& frame, const ReplayAnimation& display, float cant_angle);
    // A numbered recording preserves the last write to each marker slot,
    // even when a checkpoint was reported after the finish.
    enum class Kind { standalone, numbered };
    void save(const std::filesystem::path& file, std::string_view rider,
              std::span<const std::uint32_t> markers, std::size_t count, Kind kind = Kind::standalone) const;

private:
    using Sample = std::array<char, 109>;
    std::vector<Sample> samples_;
};
} // namespace boarder
