#pragma once

#include <array>
#include <filesystem>
#include <string_view>
#include <vector>
#include <glm/vec3.hpp>
#include <nlohmann/json_fwd.hpp>

namespace boarder {
class Installation;
struct HeightField;
struct Trajectory;

inline constexpr std::array<std::string_view, 4> course_gate_names{
    "start_point", "check_point_1", "check_point_2", "finish_point"};
struct CourseGate {
    std::size_t stage;
    glm::dvec3 center, across, vertical, normal;
    double scale;
};
std::vector<CourseGate> read_course_gates(const std::filesystem::path& file, const HeightField& grid);

nlohmann::json measure_replay_gates(const std::filesystem::path& objects, const HeightField& grid,
                                    const Trajectory& replay);
nlohmann::json inspect_course_paths(const Installation& game, std::string_view course_config);
} // namespace boarder
