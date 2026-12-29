#pragma once

namespace boarder {
class ReplayDirector;

// Playback rates feed actor cursors, never the admission clock. Controls
// and the observer publish the effective rate for the next actor pass.
class ReviewClock {
public:
    float rate() const { return effective_; }
    float requested() const { return requested_; }
    void change_speed(bool forward);
    // One original keyboard poll: Faster before Slower, using the starting sign.
    void adjust_speed(bool faster, bool slower);
    void reset() { requested_ = effective_ = 1; }
    void stop() { requested_ = effective_ = 0; }
    void finish_cycle(const ReplayDirector* rail = nullptr);

private:
    float requested_ = 1;
    float effective_ = 1;
};
} // namespace boarder
