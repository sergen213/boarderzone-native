#pragma once
#include "trajectory.hpp"
#include <glm/mat4x4.hpp>
#include <span>

namespace boarder {
struct ReplayPair;

// Display blend: index must have a successor unless fraction is zero.
glm::vec3 interpolate_position(std::span<const TrackPoint> points, std::size_t index, float fraction);

// Geometry uses the recorder cursor, not the fraction already rounded for drawing.
// At an early end a secondary can roll back its cursor but switch to the tail pair.
glm::vec3 ghost_geometry_position(std::span<const TrackPoint> points, ReplayPair pair, float cursor);

// Sample index in 100 Hz recording time. Never extrapolate past either end.
glm::vec3 position_at(std::span<const TrackPoint> points, double sample);
float replay_cant_at(std::span<const float> angles, double sample);

// Recorder geometry blends and corrects the basis even at a pair endpoint.
glm::mat3 interpolate_replay_basis(const glm::mat3& current, const glm::mat3& next, float fraction);
// Classic body and board both take the destination basis; Smooth Rider blends a named pair.
glm::mat4 replay_transform(const Trajectory& recording, ReplayPair pair, bool smooth_heading);

// Map skinned, uniformly scaled SKL positions to the recorded local frame.
glm::mat4 skeleton_to_recording(bool flip_z);
// Reversing the foot direction changes the board's longitudinal basis and offset.
glm::mat4 reversed_attachment(glm::mat4 attachment, float longitudinal_offset);
} // namespace boarder
