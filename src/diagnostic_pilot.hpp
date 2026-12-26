#pragma once

#include "ride_script.hpp"

namespace boarder {
struct LiveFrame;
struct TrackPoint;

// Diagnostic input source, never a gameplay opponent. The borrowed line
// supplies steering targets only; movement and race timing stay live.
class DiagnosticPilot {
public:
    explicit DiagnosticPilot(std::span<const TrackPoint> line);
    RideCommand steer(unsigned tick, const LiveFrame& frame, bool trick_event = false, bool on_grid = false);
private:
    std::span<const TrackPoint> line_;
    int nearest_ = 300, best_ = 0;
    unsigned stalled_ = 0, last_return_ = 0;
};
} // namespace boarder
