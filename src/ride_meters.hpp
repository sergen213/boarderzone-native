#pragma once
#include "surrender/hx.hpp"
#include "world.hpp"
#include <cstddef>
#include <span>
#include <utility>
#include <vector>

namespace boarder {
// Visible strips use the repeating atlas at U + [0.5, 1]; zero means hidden.
struct RideMeterOffsets {
    float jump = 0, flip_up = 0, flip_down = 0, spin_left = 0, spin_right = 0;
};
RideMeterOffsets ride_meter_offsets(float jump, float spin, float flip);
glm::vec3 ride_meter_position(glm::vec3 point, float scale, glm::vec3 location);
std::vector<std::pair<float, std::size_t>> ride_meter_face_order(std::span<const glm::vec3> positions,
                                                                std::span<const surrender::Triangle> faces);

class RideMeters {
public:
    explicit RideMeters(const CourseSource& source);
    // Live dispatch load fraction, first offset (spin), second offset (flip).
    void draw(render::IRenderer& renderer, int width, int height, float pixels_per_unit, float readout_bottom,
              float jump, float spin, float flip) const;
private:
    render::DrawItem frames_;
    mutable render::DrawItem jump_, spin_left_, spin_right_, flip_up_, flip_down_;
    glm::vec2 extent_{}; // Farthest edges from the lower left, in 1024 x 768 units.
};
} // namespace boarder
