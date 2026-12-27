#pragma once
#include "dust_launch.hpp"

namespace boarder {
struct HeightField;
struct TrackPoint;

struct BoardSlip {
    double forward, lateral;
    unsigned quadrant() const;
};
BoardSlip board_slip(const HeightField& grid, const TrackPoint& body, glm::vec3 velocity, glm::vec3 direction);

// The uncorrected board frame is in world space; the half extents are local X and Z.
// The rider position supplies the normal for the slip calculation, not the launch point.
DustSource dust_probe(const HeightField& grid, glm::vec3 origin, glm::vec3 velocity,
                      const glm::mat3& orientation, glm::vec2 board_half_extent, BoardSlip slip);
} // namespace boarder
