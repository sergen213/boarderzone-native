#pragma once
#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>

namespace boarder {
// A caller may pass the time of an exact record through float seconds.
// Snap that noise before selecting the destination pose. Between records
// G 1009eb7b stores the cursor as a float before taking its fraction.
inline double replay_display_tick(double ticks) {
    const double nearest = std::round(ticks);
    if (std::abs(ticks - nearest) <= 1e-9 + nearest * std::numeric_limits<float>::epsilon())
        return nearest;
    return float(ticks);
}

// Interactive DAT viewer. Only completed 10 ms updates feed back into the
// recorder clock. Rendering between updates must not round it a second time.
class ReplayPlayback {
    static constexpr auto period = std::chrono::milliseconds(10);
    std::chrono::nanoseconds remainder_{};
    float cursor_;

public:
    double sample;
    bool paused;
    double speed;

    ReplayPlayback(double first, bool initially_paused, double rate)
        : cursor_(float(first)), sample(first), paused(initially_paused), speed(rate) {}

    void seek(double target) {
        sample = target;
        cursor_ = float(target);
        remainder_ = {};
    }

    void change_speed(bool forward) {
        // G US 101406d7..10140872, EU 10140637..101407d2. The first step
        // out of slow motion is the literal .4444, not 4/9. Only forward
        // acceleration tests 8, and it tests before multiplying.
        const bool reversing = speed < 0;
        float magnitude = std::abs(float(speed));
        if (magnitude == 0) {
            speed = forward ? .1f : -.1f;
        } else {
            if (forward != reversing) {
                if (!reversing && magnitude >= 8) return;
                magnitude = magnitude == .1f ? .4444f : std::min(magnitude * 1.5f, std::numeric_limits<float>::max());
            } else if (magnitude == .1f) {
                magnitude = 0;
            } else {
                magnitude = magnitude < .5f ? .1f : magnitude * (2.f / 3.f);
            }
            speed = reversing ? -magnitude : magnitude;
        }
        seek(sample);
    }

    void toggle_pause(int last) {
        if (speed == 0) {
            speed = 1;
            paused = false;
        } else {
            paused = !paused;
        }
        if (sample >= last && speed > 0) seek(0);
    }

    void advance(std::chrono::nanoseconds elapsed, int last) {
        if (paused || speed == 0) return;
        remainder_ += elapsed;
        while (remainder_ >= period) {
            remainder_ -= period;
            cursor_ += float(speed); // G 1009eb72..1009eb7b spills every update.
            if (cursor_ < 0) {
                // G 1009eb8e..1009eba8 clears both the active and requested rate.
                seek(0);
                speed = 0;
                return;
            }
            if (cursor_ >= last && speed > 0) {
                // The standalone viewer holds the last frame, rather than
                // restarting an in-race camera and its group of ghosts.
                seek(last);
                paused = true;
                return;
            }
        }
        const double fraction = std::chrono::duration<double, std::centi>(remainder_).count();
        sample = std::clamp(cursor_ + fraction * speed, 0.0, double(last));
        if (speed > 0 && sample == last) paused = true;
    }
};

// v5 stores one position every 10 ms. Presentation only selects an existing
// sample: frame count and timer jitter never contribute to elapsed time.
inline int replay_sample(int first, int last, std::chrono::nanoseconds elapsed, double speed) {
    const double ticks = std::chrono::duration<double, std::centi>(elapsed).count() * speed;
    return first + static_cast<int>(std::clamp(ticks, 0.0, double(last - first)));
}
} // namespace boarder
