#pragma once
#include "trajectory.hpp"
#include <glm/mat4x4.hpp>
#include <span>

namespace boarder {
// Raw ghost segment: index must have a successor unless fraction is zero.
// A secondary ghost can keep its rolled-back clock but switch segments.
glm::vec3 interpolate_position(std::span<const TrackPoint> points, std::size_t index, float fraction);

// Sample index in 100 Hz recording time. Never extrapolate past either end.
glm::vec3 position_at(std::span<const TrackPoint> points, double sample);
float replay_cant_at(std::span<const float> angles, double sample);
glm::mat4 replay_transform(const Trajectory& recording, double sample, bool smooth_heading);

// Map skinned, uniformly scaled SKL positions to the recorded local frame.
glm::mat4 skeleton_to_recording(bool flip_z);
// Reversing the foot direction changes the board's longitudinal basis and offset.
glm::mat4 reversed_attachment(glm::mat4 attachment, float longitudinal_offset);
} // namespace boarder
