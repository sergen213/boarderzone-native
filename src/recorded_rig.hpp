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

// Stateful playback: the information skin can be reset independently of
// the board that was published on the preceding dispatch.
struct RecordedPublication {
    RecordedRig rig;

    std::optional<std::size_t> held_helpers() const { return held_helpers_; }

    void publish(ReplayPair pair, bool visible) {
        // G 1008024c/65: a rejected cone freezes the helper clock, not
        // the board's destination placement or stance.
        if (visible) {
            if (helper_phase_ == 0) held_helpers_ = pair.next;
            helper_phase_ = (helper_phase_ + 1) % helper_period;
        }
        rig = {held_helpers_, pair.next};
    }

    void reset(bool same_actor) {
        // G 1008dc40 resets the information skin, not the published board.
        held_helpers_.reset();
        helper_phase_ = 0;
        if (!same_actor) rig = {};
    }

private:
    static constexpr unsigned helper_period = 4;
    std::optional<std::size_t> held_helpers_;
    unsigned helper_phase_ = 0;
};
} // namespace boarder
