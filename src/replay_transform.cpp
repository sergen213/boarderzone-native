#include "replay_transform.hpp"
#include "contact_response.hpp"
#include "replay_clock.hpp"
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace boarder {
namespace {
double cursor(std::size_t count, double sample) {
    if (!count || !std::isfinite(sample)) throw std::runtime_error("Invalid recorded position sample");
    return replay_display_tick(std::clamp(sample, 0.0, double(count - 1)));
}

glm::vec3 blend_position(const TrackPoint& start, const TrackPoint& end, float remaining, float fraction) {
    // HTL 100058a0 keeps both products on the x87 stack until after their sum.
    const auto blend = [=](float from, float to) {
        return float(double(to) * fraction + double(from) * remaining);
    };
    return {blend(start.x, end.x), blend(start.y, end.y), blend(start.z, end.z)};
}
} // namespace

glm::mat3 interpolate_replay_basis(const glm::mat3& start, const glm::mat3& end, float fraction) {
    // G 1009f0ea..1009f129 stores both scaled matrices before adding them,
    // then runs the same row correction as live physics, not a true square root.
    auto rows = glm::transpose(start * (1.f - fraction) + end * fraction);
    orthonormalize_ride_rows(rows[0], rows[1], rows[2], 1e-10f);
    return glm::transpose(rows);
}

glm::vec3 interpolate_position(std::span<const TrackPoint> points, std::size_t index, float fraction) {
    const auto& start = points[index];
    if (fraction == 0) return {start.x, start.y, start.z};
    // G 100803c8 passes a stored float to the draw call; 1008de05 spills its complement.
    return blend_position(start, points[index + 1], 1.f - fraction, fraction);
}

glm::vec3 ghost_geometry_position(std::span<const TrackPoint> points, ReplayPair pair, float cursor) {
    const auto& start = points[pair.current];
    const double weight = double(cursor) - double(pair.current);
    if (pair.current == pair.next || weight == 0) return {start.x, start.y, start.z};
    // G 1009ef75 stores the weight without popping it. Subtract it from one
    // before rounding the complement at 1009ef91, independently of the draw.
    return blend_position(start, points[pair.next], float(1.0 - weight), float(weight));
}

glm::vec3 position_at(std::span<const TrackPoint> points, double sample) {
    const auto at = cursor(points.size(), sample);
    const auto index = std::size_t(at);
    return interpolate_position(points, index, float(at - index));
}

float replay_cant_at(std::span<const float> angles, double sample) {
    if (angles.empty()) return 0;
    const auto at = cursor(angles.size(), sample);
    const auto index = std::size_t(at);
    const double fraction = at - index;
    if (fraction == 0) return angles[index];
    // G 1009f18f..1009f1aa keeps the complement on the x87 stack, unlike position.
    return float(angles[index] * (1.0 - fraction) + angles[index + 1] * fraction);
}

glm::mat4 replay_transform(const Trajectory& recording, ReplayPair pair, bool smooth_heading) {
    if (recording.orientations.size() != recording.points.size())
        throw std::runtime_error("Rider placement requires v5 recording orientations");
    // G 1008df13 and 1008e038 use the second basis even at zero fraction.
    // Smooth Rider retains its exact named basis when the pair is collapsed.
    const auto& next = recording.orientations[pair.next];
    glm::mat4 world(smooth_heading && pair.current != pair.next
        ? interpolate_replay_basis(recording.orientations[pair.current], next, pair.fraction) : next);
    world[3] = glm::vec4(interpolate_position(recording.points, pair.current, pair.fraction), 1);
    return world;
}

glm::mat4 skeleton_to_recording(bool flip_z) {
    // Rz(+pi/2) Ry(-pi/2), followed by the optional output-Z reflection.
    return {{0, 0, flip_z ? -1.f : 1.f, 0}, {-1, 0, 0, 0}, {0, -1, 0, 0}, {0, 0, 0, 1}};
}

glm::mat4 reversed_attachment(glm::mat4 attachment, float longitudinal_offset) {
    // The reflected helper triangle reverses handedness. Negating the foot axis
    // before the two cross products leaves the other reflected axes unchanged.
    if (longitudinal_offset != 0) {
        const auto length = glm::length(attachment[2]);
        if (!(length > 0)) throw std::runtime_error("Invalid longitudinal board scale");
        attachment[3] -= (2.f * longitudinal_offset / length) * attachment[2];
    }
    attachment[2] = -attachment[2];
    return attachment;
}
} // namespace boarder
