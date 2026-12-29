#pragma once
#include "trajectory.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <limits>
#include <optional>
#include <span>
#include <stdexcept>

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

struct ReplayPair {
    std::size_t current, next;
    float fraction;
};

namespace replay_detail {
inline double bounded_tick(std::size_t count, double sample) {
    if (!count || !std::isfinite(sample)) throw std::runtime_error("Invalid recorded position sample");
    return std::clamp(sample, 0.0, double(count - 1));
}

// G US 101406d7..10140872, EU 10140637..101407d2. The first step
// out of slow motion is the literal .4444, not 4/9. Only forward
// acceleration tests 8, and it tests before multiplying.
inline std::optional<float> changed_speed(float rate, bool forward) {
    const bool reversing = rate < 0;
    float magnitude = std::abs(rate);
    if (!magnitude) return forward ? .1f : -.1f;
    if (forward != reversing) {
        if (!reversing && magnitude >= 8) return std::nullopt;
        magnitude = magnitude == .1f ? .4444f : std::min(magnitude * 1.5f, std::numeric_limits<float>::max());
    } else if (magnitude == .1f) {
        magnitude = 0;
    } else {
        magnitude = magnitude < .5f ? .1f : magnitude * (2.f / 3.f);
    }
    return reversing ? -magnitude : magnitude;
}
} // namespace replay_detail

inline ReplayPair replay_pair(std::size_t count, double sample) {
    const auto last = count - 1;
    const double bounded = replay_detail::bounded_tick(count, sample);
    const double ticks = bounded == double(last) ? bounded : std::min(double(float(bounded)), double(last));
    const auto whole = static_cast<std::size_t>(ticks);
    // G 1009ebb8 FISTP after the binary32 cursor-minus-.5 spill. With
    // nearest-even, only an exact odd tick selects the preceding segment.
    // Resolving that tie here avoids inheriting the host rounding mode.
    const auto current = whole - ((whole % 2 != 0) && ticks == double(whole));
    if (current == last) return {last, last, 0};
    return {current, current + 1, float(ticks - double(current))};
}

inline ReplayPair named_pair(std::size_t count, double sample) {
    const double ticks = std::min(replay_display_tick(replay_detail::bounded_tick(count, sample)), double(count - 1));
    const auto current = static_cast<std::size_t>(ticks);
    const float fraction = float(ticks - double(current));
    return {current, current + (fraction != 0), fraction};
}

// Secondary Guide/comparison actors advance once per completed race dispatch.
// This does not select the clock of the interactive DAT viewer or its raw records.
class LiveGhostClock {
public:
    explicit LiveGhostClock(std::span<const TrackPoint> points)
        : count_(points.size()), end_(1) {
        // G 1009ebb8: only even starts are tested at unit speed with
        // nearest-even rounding. A zero at the destination is not an end.
        std::size_t start = 0;
        for (; start < count_ - 1; start += 2) {
            const auto& p = points[start];
            if (p.x == 0 && p.y == 0 && p.z == 0) break;
        }
        end_ = std::max(start, std::size_t{1});
    }

    ReplayPair pair_at(std::size_t completed) const {
        if (count_ == 1) return {0, 0, 0};
        if (completed < end_) {
            const auto start = completed - completed % 2;
            return {start, start + 1, float(completed - start)};
        }
        // G 1009ec2c..1009ecea: undo the step, then replace only the segment
        // index. Keep the signed weight: an early end can extrapolate.
        const auto start = count_ - 2;
        return {start, start + 1, float(double(end_ - 1) - double(start))};
    }

    std::optional<std::size_t> sample_at(std::size_t completed) const {
        if (completed < end_) return completed;
        return std::nullopt; // The held state is not a named sample.
    }

private:
    std::size_t count_, end_;
};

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
        if (const auto rate = replay_detail::changed_speed(float(speed), forward)) {
            speed = *rate;
            seek(sample);
        }
    }

    void toggle_pause(int last) {
        if (speed == 0) {
            seek(sample);
            speed = 1;
            paused = false;
        } else {
            paused = !paused;
        }
        if (sample >= last && speed > 0) seek(0);
    }

    void advance(std::chrono::nanoseconds elapsed, int last) {
        if (speed != 0) advance(elapsed, last, [this] { return speed; }, [](double) {});
    }

    // Timed course shots publish the rate for the following completed
    // update, even when the rider's cursor is stopped.
    template<class Rate, class Observe>
    void advance(std::chrono::nanoseconds elapsed, int last, Rate effective_speed, Observe observe) {
        if (paused) return;
        remainder_ += elapsed;
        auto rate = effective_speed();
        while (remainder_ >= period) {
            remainder_ -= period;
            cursor_ += float(rate); // G 1009eb72..1009eb7b spills every update.
            if (cursor_ < 0) {
                // G 1009eb8e..1009eba8 clears both the active and requested rate.
                seek(0);
                speed = 0;
                observe(cursor_);
                return;
            }
            if (cursor_ >= last && rate > 0) {
                // The standalone viewer holds the last frame instead of looping.
                seek(last);
                paused = true;
                observe(cursor_);
                return;
            }
            observe(cursor_);
            rate = effective_speed();
        }
        const double fraction = std::chrono::duration<double, std::centi>(remainder_).count();
        sample = std::clamp(cursor_ + fraction * rate, 0.0, double(last));
        if (rate > 0 && sample == last) paused = true;
    }
};

// v5 stores one position every 10 ms. Presentation only selects an existing
// sample: frame count and timer jitter never contribute to elapsed time.
inline int replay_sample(int first, int last, std::chrono::nanoseconds elapsed, double speed) {
    const double ticks = std::chrono::duration<double, std::centi>(elapsed).count() * speed;
    return first + static_cast<int>(std::clamp(ticks, 0.0, double(last - first)));
}
} // namespace boarder
