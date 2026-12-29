#pragma once

#include <array>
#include <span>
#include <string_view>

namespace boarder {
class Installation;

struct TrickHit {
    unsigned samples = 1;
    int side = 0, flips = 0, half_turns = 0;
    float height = 0, grab_ratio = 0, landing = 0;
    bool alley_oop = false, fakie = false, fell = false;
};

struct TrickWeights {
    float p180 = 1, alley_oop = 1, flip = 1, grab = 1, to_fakie = 0;
    float offset = 0, landing = 0, clamp = 10;
};

struct TrickAmplitude {
    float max_height = 15, height_offset = 0, height_max_points = 10;

    double points(float clearance) const;
};

struct TrickJudge {
    bool halfpipe = false;
    TrickWeights bigair, non_rotation, rotation;
    TrickAmplitude bigair_amplitude, pipe_amplitude;
    float fall_factor = .25f;
    unsigned min_rot_hits = 5, min_non_rot_hits = 1;
};

struct TrickScore {
    // Amplitude, non-rotation, rotation, technical. Big Air uses only the outer two.
    std::array<float, 4> components{};
    float total = 0;
};

TrickJudge read_trick_judge(const Installation& game, std::string_view course_config);
TrickScore judge_tricks(const TrickJudge& judge, std::span<const TrickHit> hits);
} // namespace boarder
