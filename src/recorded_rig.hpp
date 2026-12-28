#pragma once

#include "replay_clock.hpp"
#include <optional>

namespace boarder {
// The information skin and the board's rigid placement can come from
// different records. A reset can also seed one without changing the other.
struct RecordedRig {
    std::optional<std::size_t> helpers, placement;

    // Standalone viewer: integral, all-accepted dispatches starting at tick 0.
    static RecordedRig before(std::size_t count, std::size_t tick) {
        return tick == 0 ? RecordedRig{} : after(count, tick - 1);
    }

    static RecordedRig after(std::size_t count, std::size_t tick, unsigned period = 4) {
        const auto placement = replay_pair(count, double(tick)).next;
        const auto phase_zero = tick - tick % period;
        return {phase_zero == tick ? placement : replay_pair(count, double(phase_zero)).next, placement};
    }
};
} // namespace boarder
