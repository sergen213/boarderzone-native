#pragma once

#include <array>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace boarder {
struct TimeRow {
    std::string rider, light, date;
    std::array<float, 3> times{};
    bool has_replay = false;
};

struct TrickRow {
    std::string rider, light, date;
    // Native judge order: amplitude, non-rotation, rotation, technical.
    std::array<float, 4> components{};
    enum class SumOrder { result, saved };
    SumOrder sum_order = SumOrder::result;
    float total() const;
};

std::string standings_clock(float seconds);
std::vector<TimeRow> read_times(const std::filesystem::path& file);
std::vector<TrickRow> read_scores(const std::filesystem::path& file);
std::string encode_times(std::span<const TimeRow> rows);
std::string encode_scores(std::span<const TrickRow> rows);
} // namespace boarder
