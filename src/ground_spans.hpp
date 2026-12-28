#pragma once

#include <vector>

namespace boarder {
// Unclipped world coordinates. Both endpoints are samples. A span covers
// [left,right) by [z,z+8), not the interval between successive scan results.
struct GroundSpan {
    int z = 0, left = 0, right = 0;
};

struct GroundBand {
    unsigned level = 0; // 0,1,2 correspond to world strides 2,4,8
    std::vector<GroundSpan> rows;
};
} // namespace boarder
