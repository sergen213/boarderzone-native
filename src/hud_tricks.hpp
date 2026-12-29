#pragma once
#include "score_table.hpp"

#include <cmath>
#include <format>
#include <span>
#include <string>
#include <string_view>

namespace boarder {
struct HudTrickRecord {
    std::string_view rider;
    float value;
};

// B 425682..4256cc: both qualification (3/4) and Arcade (9/10)
// read the first row of the sorted book, not the current rider's marks.
inline HudTrickRecord hud_score(std::span<const TrickRow> scores) {
    // B 461110 / 461270: the empty book still has a name and numeric target.
    if (scores.empty()) return {"housemarque", 0};
    return {scores.front().rider, scores.front().total()};
}

// G 10045e42 (live) and 1004597a (replay): legacy %3.3f rounds ties
// away from zero. The results table truncates to hundredths separately.
inline std::string hud_score(float value) {
    return std::format("{:.3f}", std::round(double(value) * 1000) / 1000);
}

struct HudTricks {
    std::string_view caption;
    float x, y, alpha;
};

// G 100aaf97 and 100ac58e write the landing name and FALL! to the same
// line. The finish verdict blanks it (100aa24f) without detaching the
// tracker, so a pending hit can still publish a caption during runout.
constexpr HudTricks hud_tricks(std::string_view caption) {
    // G 10043502, 10044569: unit-scale proportional text, left anchored.
    // SR_UIT 1000e139..1000e23a: default style zero, white at 80% opacity.
    return {caption, 36, 290, .8f};
}
} // namespace boarder
