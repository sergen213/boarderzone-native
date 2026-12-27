#include "path_summary.hpp"
#include "installation.hpp"
#include "trajectory.hpp"

#include <charconv>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <nlohmann/json.hpp>

namespace boarder {
std::string_view ai_path_digits(std::string_view filename) {
    constexpr std::string_view prefix = "ai_path_", suffix = ".dat";
    if (!filename.starts_with(prefix) || !filename.ends_with(suffix)) return {};
    const auto digits = filename.substr(prefix.size(), filename.size() - prefix.size() - suffix.size());
    if ((digits.size() > 1 && digits.front() == '0') || digits.find_first_not_of("0123456789") != digits.npos)
        return {};
    return digits;
}

namespace {
using nlohmann::json;

// Inspector limits, not limits inferred for the original AI manager.
constexpr std::size_t max_paths = 4096;
constexpr std::uintmax_t max_path_bytes = 64 * 1024 * 1024;
constexpr std::uintmax_t max_summary_bytes = 256 * 1024;

std::vector<fs::path> numbered_paths(const fs::path& directory) {
    std::vector<fs::path> paths;
    std::uintmax_t remaining = max_path_bytes;
    for (const auto& entry : fs::directory_iterator(directory)) {
        const auto filename = entry.path().filename();
        if (filename.native().find_first_of(":\\") != std::string::npos) continue;
        const auto name = resource_key(filename.native());
        const auto digits = ai_path_digits(name);
        if (digits.empty()) continue;
        std::size_t number;
        const auto parsed = std::from_chars(digits.data(), digits.data() + digits.size(), number);
        if (parsed.ec != std::errc{} || number >= max_paths)
            throw std::runtime_error("AI path number exceeds inspection limit: " + name);
        if (number >= paths.size()) paths.resize(number + 1);
        if (!paths[number].empty()) throw std::runtime_error("Ambiguous AI path: " + name);
        if (!fs::is_regular_file(entry.symlink_status())) throw std::runtime_error("Not a regular AI path: " + name);
        const auto bytes = entry.file_size();
        if (bytes > remaining) throw std::runtime_error("AI paths exceed inspection size limit: " + directory.string());
        remaining -= bytes;
        paths[number] = entry.path();
    }
    // Supreme_Game 10126266..10126519 probes consecutive files until the first open failure.
    for (std::size_t i = 0; i < paths.size(); ++i)
        if (paths[i].empty()) throw std::runtime_error("Gap in AI paths before end of set: missing AI_Path_" +
                                                       std::to_string(i) + ".dat in " + directory.string());
    return paths;
}

std::string_view token(std::string_view& text, std::string_view whitespace) {
    const auto start = text.find_first_not_of(whitespace);
    if (start == text.npos) return {};
    text.remove_prefix(start);
    const auto field = text.substr(0, text.find_first_of(whitespace));
    text.remove_prefix(field.size());
    return field;
}

template<class T>
bool numeric(std::string_view field, T& value) {
    if (field.empty()) return false;
    const auto end = field.data() + field.size();
    const auto [next, error] = std::from_chars(field.data(), end, value);
    return error == std::errc{} && next == end;
}
} // namespace

std::vector<PathStatistics> read_path_summary(const fs::path& file, std::size_t path_count, PathSummaryUse use) {
    // US 101268e9 / EU 10126849: failed open leaves all race slots at
    // their defaults. An indexed summary can disappear before the grid reload.
    const bool race = use == PathSummaryUse::Race;
    const auto status = fs::symlink_status(file);
    if (race && status.type() == fs::file_type::not_found) return {};
    if (!fs::is_regular_file(status))
        throw std::runtime_error("Not a regular AI path summary: " + file.string());
    const auto bytes = fs::file_size(file);
    if (bytes > max_summary_bytes) throw std::runtime_error("AI path summary too large: " + file.string());
    std::ifstream input(file, std::ios::binary);
    if (race && !input.is_open()) return {};
    std::string text(bytes, '\0');
    if (!input.read(text.data(), bytes)) throw std::runtime_error("Cannot read AI path summary: " + file.string());

    // G 10126996..10126a26 extracts int/float/int from the stream, replacing
    // the first int with the ordinal. Only the inspector requires numbered lines.
    const std::string_view whitespace = race ? " \t\r\n\v\f" : " \t\r";
    std::string_view remaining(text);
    std::vector<PathStatistics> records;
    while (!race || records.size() < path_count) {
        const auto start = remaining.find_first_not_of(race ? whitespace : " \t\r\n");
        if (start == remaining.npos) break;
        if (records.size() == path_count)
            throw std::runtime_error("AI path summary references missing AI_Path_" + std::to_string(path_count) +
                                     ".dat: " + file.string());
        remaining.remove_prefix(start);
        std::string_view line;
        if (!race) {
            line = remaining.substr(0, remaining.find('\n'));
            remaining.remove_prefix(line.size());
        }
        auto& fields = race ? remaining : line;
        std::int32_t number;
        PathStatistics row;
        if (!numeric(token(fields, whitespace), number) ||
            (!race && number != static_cast<std::int32_t>(records.size())) ||
            !numeric(token(fields, whitespace), row.seconds) || !std::isfinite(row.seconds) || row.seconds <= 0 ||
            !numeric(token(fields, whitespace), row.teleports) || row.teleports < 0 ||
            (!race && !token(fields, whitespace).empty()))
            throw std::runtime_error("Invalid statistics for AI path " + std::to_string(records.size()) +
                                     ": " + file.string());
        records.push_back(row);
    }
    return records;
}

json inspect_path_summary(const fs::path& file) {
    const auto paths = numbered_paths(file.has_parent_path() ? file.parent_path() : fs::path("."));
    const auto records = read_path_summary(file, paths.size());
    json rows = json::array();
    for (std::size_t i = 0; i < paths.size(); ++i) {
        const bool recorded = i < records.size();
        const auto [seconds, teleports] = recorded ? records[i] : PathStatistics{};
        const auto path = read_trajectory_data(paths[i]);
        if (path.tags.empty()) throw std::runtime_error("Expected an AI path, not a replay: " + paths[i].string());
        rows.push_back({{"number", i}, {"file", paths[i].filename().string()}, {"samples", path.points.size()},
                        {"recorded", recorded}, {"seconds", seconds}, {"teleports", teleports}});
    }
    return {{"format", "AI path summary"}, {"records", records.size()}, {"paths", std::move(rows)}};
}
} // namespace boarder
