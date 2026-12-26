#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string_view>
#include <vector>
#include <nlohmann/json_fwd.hpp>

namespace boarder {
// Extract the canonical decimal suffix from a lowercase AI_Path_N.dat basename.
std::string_view ai_path_digits(std::string_view filename);

struct PathStatistics {
    float seconds = 600;
    std::int32_t teleports = 0;
};
enum class PathSummaryUse { Inspection, Race };
// Only recorded rows. Trailing paths without a row use the manager's defaults.
// Races consume triples in file order up to path_count; inspection requires one numbered triple per line.
std::vector<PathStatistics> read_path_summary(const std::filesystem::path& file, std::size_t path_count,
                                              PathSummaryUse use = PathSummaryUse::Inspection);
nlohmann::json inspect_path_summary(const std::filesystem::path& file);
} // namespace boarder
