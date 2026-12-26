#pragma once
#include "trick_judge.hpp"

#include <string>
#include <vector>

namespace boarder {
struct TrickSpeech {
    std::string_view rule;
    std::vector<std::string> trick; // TRICK_NAME tokens, in playback order.
    bool clear = false; // An empty rule can still interrupt an earlier call.
    bool idle_only = false;
};

struct TrickDescription {
    int gesture = 0; // Longest uninterrupted grab, G 10095d90 index.
    bool switched = false;
    bool flip_started = false; // A launch impulse, even without a complete flip.
};

// When requested, replace the HUD caption with the same trick in display spelling.
TrickSpeech landing_speech(const TrickHit& hit, TrickDescription description, double amplitude,
                           std::string* caption = nullptr);
TrickSpeech score_speech(const TrickJudge& judge, const TrickScore& score);
} // namespace boarder
