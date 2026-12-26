#pragma once
#include "replay_animation.hpp"

#include <filesystem>
#include <array>
#include <span>
#include <cstdint>
#include <string>
#include <glm/mat3x3.hpp>
#include <vector>
#include <nlohmann/json_fwd.hpp>

namespace boarder {
struct TrackPoint { float x, y, z; };
// G 1009efd0: forward difference at 100 Hz. Hold the last position
// instead of reading a trailing, unused DAT record.
inline glm::vec3 replay_velocity(std::span<const TrackPoint> points, std::size_t index) {
    if (index + 1 == points.size()) return glm::vec3(0);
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
    // Stored by v5 for each physics update. Zero also includes object hits.
    std::vector<std::uint8_t> no_contact; // populated for 3D playback and motion analysis
    std::vector<float> parameters; // AI speed limits or jump magnitudes, indexed like tags
};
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
