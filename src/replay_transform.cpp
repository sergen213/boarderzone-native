#include "replay_transform.hpp"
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

glm::vec3 interpolate_position(std::span<const TrackPoint> points, std::size_t index, float fraction) {
    const auto& start = points[index];
    if (fraction == 0) return {start.x, start.y, start.z};
    const auto& end = points[index + 1];
    // G 1008de05 stores the complementary weight as float. HTL 100058a0
    // keeps both products on the x87 stack until after their sum.
    const float remaining = 1.f - fraction;
    const auto blend = [=](float from, float to) {
        return float(double(to) * fraction + double(from) * remaining);
    };
    return {blend(start.x, end.x), blend(start.y, end.y), blend(start.z, end.z)};
}

// HMG_HTL_2!M3x3_Gram_Schmidt processes successive rows, not GLM columns.
// A damaged recording can contain two valid but opposite adjacent axes.
glm::mat3 interpolate_orientation(const glm::mat3& start, const glm::mat3& end, float fraction) {
    auto rows = glm::transpose(start * (1.f - fraction) + end * fraction);
    for (int row = 0; row < 3; ++row) {
        const auto original = rows[row];
        for (int previous = 0; previous < row; ++previous)
            rows[row] -= rows[previous] * glm::dot(rows[previous], original);
        const float squared = glm::dot(rows[row], rows[row]);
        if (!(squared > 1e-10f)) throw std::runtime_error("Degenerate interpolated replay orientation");
        rows[row] /= std::sqrt(squared);
    }
    return glm::transpose(rows);
}
} // namespace

glm::vec3 position_at(std::span<const TrackPoint> points, double sample) {
    const auto at = cursor(points.size(), sample);
    const auto index = std::size_t(at);
    return interpolate_position(points, index, float(at - index));
}

glm::mat4 replay_transform(const Trajectory& recording, double sample, bool smooth_heading) {
    const auto at = cursor(recording.points.size(), sample);
    if (recording.orientations.size() != recording.points.size())
        throw std::runtime_error("Rider placement requires v5 recording orientations");
    const auto index = std::size_t(at);
    const float fraction = float(at - index);
    const auto& basis = recording.orientations[index];
    // G 1008df13 and 1008e038 pass the destination record's orientation to
    // both nodes, unlike the interpolated camera basis at 1009f070.
    glm::mat4 world(basis);
    if (fraction != 0) {
        const auto& next = recording.orientations[index + 1];
        world = glm::mat4(smooth_heading ? interpolate_orientation(basis, next, fraction) : next);
    }
    world[3] = glm::vec4(interpolate_position(recording.points, index, fraction), 1);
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
