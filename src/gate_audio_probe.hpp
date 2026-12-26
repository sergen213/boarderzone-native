#pragma once

#include <cstddef>
#include <span>
#include <nlohmann/json_fwd.hpp>

namespace boarder {
class Installation;

struct GateCrossing {
    unsigned tick; // Zero-based simulation step (completed LiveFrame::tick - 1).
    std::size_t gate; // Index in LiveRide::gate_ticks(), including alternate planes.
};

// Replay the Village Easy solo crossings before opening any hardware audio device.
nlohmann::json check_gate_audio(const Installation& game, std::span<const GateCrossing> crossings);
} // namespace boarder
