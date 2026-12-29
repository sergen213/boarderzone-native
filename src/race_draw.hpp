#pragma once
#include "camera_history.hpp"
#include "ride_sound_event.hpp"
#include <array>
#include <cstdint>
#include <optional>

namespace boarder {
// G 100a0ec2 derives each rider's initial spatial refresh phase from
// allocation bits 9–10. Use stable grid lanes, never native pointers.
using SoundIndexPhases = std::array<unsigned char, 6>;
inline constexpr SoundIndexPhases staggered_sound_indices{0, 1, 2, 3, 0, 1};

// State immediately before drawing the first opponent's route for this grid.
struct RaceDraw {
    std::uint32_t seed;
    unsigned last_unranked;
    CameraVelocityHistory observer{};
    unsigned sound_phase = 0;
    // Earlier course load seed for a cold Championship start, not the pre-route seed.
    std::optional<std::uint32_t> load_seed{};
    // Separate from the shared six-call observer clock. Older tapes used all zeroes.
    SoundIndexPhases sound_indices = staggered_sound_indices;
    SpeechClock speech_clock = SpeechClock::reference;
    bool operator==(const RaceDraw&) const = default;
};
} // namespace boarder
