#pragma once

#include <chrono>
#include <thread>

namespace boarder {
// Limit interactive frame starts, before the event pump. The simulation still
// measures elapsed time independently, including rendering and any oversleep.
class FramePacer {
    using Clock = std::chrono::steady_clock;

public:
    explicit FramePacer(int fps) : fps_(fps) {}

    void wait() {
        if (!fps_) return;
        if (frame_) std::this_thread::sleep_until(next_);
        schedule(Clock::now());
    }

    // Given the actual start (after waking), schedule the following frame.
    // Keep a fixed phase through normal jitter, but discard missed frames
    // after a stall rather than trying to present them back to back.
    Clock::time_point schedule(Clock::time_point start) {
        if (!fps_) return start;
        if (!frame_ || start >= next_ + std::chrono::nanoseconds(1'000'000'000 / fps_)) {
            origin_ = start;
            frame_ = 0;
        } else if (frame_ == fps_) {
            origin_ = next_;
            frame_ = 0;
        }
        // Divide the entire offset, not the interval: e.g. 60 frames
        // take exactly one second, including the fractional nanoseconds.
        next_ = origin_ + std::chrono::nanoseconds(1'000'000'000LL * ++frame_ / fps_);
        return next_;
    }

private:
    int fps_, frame_ = 0;
    Clock::time_point origin_{}, next_{};
};
} // namespace boarder
