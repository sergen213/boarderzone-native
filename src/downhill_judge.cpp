#include "new_downhill.hpp"

namespace boarder {
namespace {
// Supreme_Game 100a9e50 in both editions selects these case-sensitive
// sections. The original judge supplies the math; these rules set the scale
// for the authored takeoffs, not the taller stock venues.
constexpr std::string_view ramp_rules = R"(Bigair_Amplitude {
    max_height = 6;
    height_offset = -0.5;
    height_max_points = 9;
};
Bigair {
    p180 = 2;
    alley_oop = 0;
    flip = 4;
    grab = 5;
    to_fakie = 1;
    offset = 0;
    landing = 3;
    clamp = 14;
};
Misc {
    bigair_fall_point_factor = 0.25;
};
)";

// A plain wall 180 is worth little; a held grab earns the straight category,
// while the technical average asks for two rotations and one straight.
constexpr std::string_view pipe_rules = R"(Pipe_Amplitude {
    max_height = 4.5;
    height_offset = -0.5;
    height_max_points = 9;
};
Non_Rotation {
    p180 = 0.5;
    alley_oop = 0.5;
    flip = 0;
    grab = 6;
    to_fakie = 1;
    offset = -0.5;
    landing = 2;
    clamp = 9;
};
Rotation {
    p180 = 2.25;
    alley_oop = 1;
    flip = 5;
    grab = 4;
    to_fakie = 1;
    offset = 0;
    landing = 2;
    clamp = 13;
};
Misc {
    pipe_fall_point_factor = 0.375;
    min_rot_hits = 2;
    min_non_rot_hits = 1;
};
)";
} // namespace

void add_downhill_judge(DownhillFiles& files, const DownhillDesign& design) {
    files.push_back({"judge.txt", std::string(design.mode == CourseMode::BigAir ? ramp_rules : pipe_rules)});
}
} // namespace boarder
