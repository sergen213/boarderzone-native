#pragma once
#include "replay_animation.hpp"

#include <filesystem>
#include <array>
#include <cmath>
#include <cstddef>
#include <span>
#include <cstdint>
#include <string>
#include <glm/geometric.hpp>
#include <glm/mat3x3.hpp>
#include <vector>
#include <nlohmann/json_fwd.hpp>

namespace boarder {
struct AiRoutePoint { std::uint32_t tag; float x, z, parameter; };
inline constexpr std::size_t max_ai_route_points = 16 * 1024 * 1024 / 16;

// Headerless DAT records. Preserve every supplied word; the caller validates new recordings.
std::string encode_ai_route(std::span<const AiRoutePoint> points);
void append_ai_route_point(std::string& bytes, const AiRoutePoint& point);

struct TrackPoint { float x, y, z; };
// At 2^20 a float has already lost 1/8 m precision. Larger values are
// unsafe for the camera, map and 100 Hz speed arithmetic.
inline bool playable_replay_position(TrackPoint point) {
    constexpr float limit = 1 << 20;
    return std::abs(point.x) < limit && std::abs(point.y) < limit && std::abs(point.z) < limit;
}
// The v5 DAT has no recovery marker. For presentation, treat a jump from
// index to index + 1 as a cut only if it exceeds 100 m/s and is more than
// five times longer than each available neighboring step.
inline bool recording_cut(std::span<const TrackPoint> points, std::size_t index) {
    if (index >= points.size() || index + 1 == points.size()) return false;
    const auto step_squared = [&](std::size_t at) {
        const auto& from = points[at];
        const auto& to = points[at + 1];
        const glm::vec3 delta{to.x - from.x, to.y - from.y, to.z - from.z};
        return glm::dot(delta, delta);
    };
    const float step = step_squared(index);
    if (step <= 1.f) return false;
    const float neighbor_limit = step / 25.f;
    return (!index || step_squared(index - 1) < neighbor_limit) &&
           (index + 2 == points.size() || step_squared(index + 1) < neighbor_limit);
}
// G 1009efd0: forward difference at 100 Hz. Hold the last position
// instead of reading a trailing, unused DAT record.
inline glm::vec3 replay_velocity(std::span<const TrackPoint> points, std::size_t index) {
    if (index >= points.size() || index + 1 == points.size()) return glm::vec3(0);
    const auto& here = points[index];
    const auto& next = points[index + 1];
    return glm::vec3(next.x - here.x, next.y - here.y, next.z - here.z) * 100.f;
}
struct Trajectory {
    std::string rider;
    std::vector<std::uint32_t> markers;
    std::vector<TrackPoint> points;
    std::array<unsigned, 3> path_tags{};
    std::vector<std::uint8_t> tags; // AI records only
    std::vector<glm::mat3> orientations; // v5, requested separately for 3D playback
    std::vector<float> cant_angles; // signed control values, requested with orientations
    // Stored by v5 for each physics update. Zero also includes object hits.
    std::vector<std::uint8_t> no_contact; // populated for 3D playback and motion analysis
    std::vector<float> parameters; // AI speed limits or jump magnitudes, indexed like tags
};
// Check the table's extent, not its order. Gate callbacks write slots
// independently; zero can be the on-disk value of an untouched slot.
bool valid_replay_markers(std::span<const std::uint32_t> markers, std::size_t samples);
// Only for known AI paths: the first control tag can overlap a retired replay version.
Trajectory read_ai_path(const std::filesystem::path& file, bool keep_controls = true);
// Optional output is replaced with all v5 blend records, or cleared for an AI path.
Trajectory read_trajectory_data(const std::filesystem::path& file, bool with_orientation = false,
                                std::vector<ReplayAnimation>* animations = nullptr);
// Replay only: validate all poses and transforms even if the caller only needs positions.
Trajectory read_replay_motion(const std::filesystem::path& file, bool with_orientation = false,
                              std::vector<ReplayAnimation>* animations = nullptr);
std::vector<TrackPoint> read_trajectory(const std::filesystem::path& file);
nlohmann::json inspect_trajectory(const std::filesystem::path& file, bool replay_only = false);
nlohmann::json inspect_replay_pose(const std::filesystem::path& file, std::size_t index);
std::vector<ReplayAnimation> read_replay_animations(const std::filesystem::path& file);
nlohmann::json inspect_scores(const std::filesystem::path& file);
} // namespace boarder
