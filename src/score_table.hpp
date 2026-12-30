#pragma once

#include "save_data.hpp"

#include <array>
#include <cstdint>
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

inline constexpr std::size_t record_display_limit = 100;
struct RecordTop {
    std::size_t count, selected; // Absolute zero-based rank, or count if off-list.
};
RecordTop record_top(std::size_t count, std::size_t place);

class ReplayResultsScroll {
public:
    ReplayResultsScroll() = default;
    // The heading is row zero and travels with the scores.
    ReplayResultsScroll(std::size_t rows, std::size_t visible, float pitch);
    void poll(bool up, bool down); // Each replay dispatch, including entry.
    void advance(std::int64_t cycles); // Once per Paint, in visible 100 Hz cycles.
    std::size_t first() const { return whole_ > visible_ ? whole_ - visible_ : 0; }
    std::size_t end() const { return whole_ < rows_ ? whole_ + 1 : rows_; }
    float y(std::size_t absolute_row) const;
    float alpha(std::size_t absolute_row) const;

private:
    std::size_t rows_ = 0, visible_ = 0, target_ = 0;
    float pitch_ = 0, speed_ = 30;
    double position_ = 0;
    std::size_t whole_ = 0;
    float fraction_ = 0;
};

std::string standings_clock(float seconds);
std::string standings_points(float value);
std::vector<TimeRow> read_times(const std::filesystem::path& file, SaveLiteralMode mode = SaveLiteralMode::Windows);
std::vector<TrickRow> read_scores(const std::filesystem::path& file, SaveLiteralMode mode = SaveLiteralMode::Windows);
std::string encode_times(std::span<const TimeRow> rows);
std::string encode_scores(std::span<const TrickRow> rows);
} // namespace boarder
