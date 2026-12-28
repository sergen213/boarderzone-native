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

// The one-based place belongs to the newly appended score, behind older ties.
std::size_t trick_score_place(std::span<const TrickRow> sorted_scores, float total);
struct TrickTopWindow {
    std::size_t first, end; // Absolute half-open bounds in the ranked list.
    std::size_t selected;   // Window-relative, or end - first when off the list.
};
TrickTopWindow trick_top_window(std::size_t count, std::size_t place, std::size_t visible);

std::string standings_clock(float seconds);
std::vector<TimeRow> read_times(const std::filesystem::path& file);
std::vector<TrickRow> read_scores(const std::filesystem::path& file);
std::string encode_times(std::span<const TimeRow> rows);
std::string encode_scores(std::span<const TrickRow> rows);
} // namespace boarder
