#include "score_table.hpp"
#include "grandma_literal.hpp"
#include "installation.hpp"
#include "legacy_text.hpp"
#include "trajectory.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <fstream>
#include <functional>
#include <locale>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace boarder {
namespace {
constexpr std::size_t table_limit = 1024 * 1024;
// B 43da5a–43da90 writes rotation before non-rotation.
constexpr std::array judge_order{0, 2, 1, 3};

std::string read_text(std::istream& input, SaveLiteralMode mode) {
    if ((input >> std::ws).get() != '"') throw std::runtime_error("Invalid quoted score field");
    std::string bytes;
    // Timed (US 45eaf9 / EU 45e9c9) and judged (US 43d5be / EU
    // 43d5ae) invoke Grandma Get_Literal. Older native books wrote raw bytes.
    while (input) {
        char byte;
        if (!input.get(byte)) break;
        if (byte == '"') return bytes.empty() ? std::string{} : decode_player_text(bytes);
        if (byte == '\\' && mode == SaveLiteralMode::Windows) {
            if (!input.get(byte)) break;
            byte = grandma_escaped_byte(byte, [&] { return input.peek(); }, [&] { input.get(); });
        }
        bytes += byte;
    }
    throw std::runtime_error("Unterminated quoted score field");
}

// Keep decimal times as doubles for the existing inspector, but read game
// clocks directly into binary32. Both consumers visit the file only once.
template<class Row>
void parse_table(const fs::path& file, SaveLiteralMode literal_mode, auto consume) {
    if (fs::file_size(file) > table_limit) throw std::runtime_error("Score table too large");
    std::ifstream input(file);
    input.imbue(std::locale::classic());
    auto delimiter = [&](char expected) {
        if ((input >> std::ws).get() != expected) throw std::runtime_error("Malformed score table: " + file.string());
    };
    auto number = [&](auto& value) {
        delimiter(',');
        if (!(input >> value) || !std::isfinite(value)) throw std::runtime_error("Invalid score number");
    };
    auto take_comma = [&] {
        if ((input >> std::ws).peek() != ',') return false;
        input.get();
        return true;
    };
    enum class TimeFormat { unknown, legacy, flagged };
    auto format = TimeFormat::unknown;
    delimiter('{');
    bool more = (input >> std::ws).peek() != '}';
    while (more) {
        Row row;
        row.rider = read_text(input, literal_mode);
        if constexpr (requires { row.times; }) {
            for (auto& time : row.times) number(time);
        } else {
            for (auto i : judge_order) number(row.components[i]);
            row.sum_order = TrickRow::SumOrder::saved;
            if (!std::isfinite(row.total())) throw std::runtime_error("Invalid score total");
        }
        delimiter(',');
        row.light = read_text(input, literal_mode);
        delimiter(',');
        row.date = read_text(input, literal_mode);
        more = take_comma();
        if constexpr (requires { row.has_replay; }) {
            // US 45ed75 / EU 45ec45 retry the entire file without flags.
            // A quoted next rider or the closing brace distinguishes that
            // format without swallowing a malformed integer or mixing rows.
            const auto row_format = !more || (input >> std::ws).peek() == '"'
                ? TimeFormat::legacy : TimeFormat::flagged;
            if (format != TimeFormat::unknown && format != row_format)
                throw std::runtime_error("Mixed high time formats");
            format = row_format;
            if (format == TimeFormat::legacy) {
                row.has_replay = true;
            } else {
                // B 45eb6b reads a signed int, not a slot or a filename.
                int flag;
                if (!(input >> flag)) throw std::runtime_error("Invalid score flag");
                row.has_replay = flag != 0;
                more = take_comma();
            }
        }
        consume(std::move(row));
    }
    delimiter('}');
    if (!(input >> std::ws).eof()) throw std::runtime_error("Trailing score data");
}

void append_text(std::string& out, std::string_view text) {
    out += '"';
    while (!text.empty()) {
        const auto c = take_latin1_byte(text);
        if (c < 32 || c == 127) throw std::runtime_error("Invalid character in score field");
        if (out.size() >= table_limit) throw std::runtime_error("Score table too large");
        // The hosts' raw writers did not escape these, but both readers
        // understand Grandma escapes. Keep the fields unambiguous on reload.
        if (c == '"' || c == '\\') out += '\\';
        out += static_cast<char>(c);
    }
    out += '"';
}

void append_number(std::string& out, float value) {
    if (!std::isfinite(value)) throw std::runtime_error("Invalid score number");
    out += ',';
    append_windows_float(out, value);
}

template<class Row>
std::string encode_table(std::span<const Row> rows) {
    std::string out = "{\r\n";
    for (const auto& row : rows) {
        out += '\t';
        append_text(out, row.rider);
        if constexpr (requires { row.times; }) {
            for (float time : row.times) append_number(out, time);
        } else {
            if (!std::isfinite(row.total())) throw std::runtime_error("Invalid score total");
            for (auto i : judge_order) append_number(out, row.components[i]);
        }
        out += ',';
        append_text(out, row.light);
        out += ',';
        append_text(out, row.date);
        if constexpr (requires { row.has_replay; }) out += row.has_replay ? ",1" : ",0";
        out += &row == &rows.back() ? " \r\n" : ",\r\n";
    }
    out += "}\r\n";
    if (out.size() > table_limit) throw std::runtime_error("Score table too large");
    return out;
}
} // namespace

float TrickRow::total() const {
    // US 43e1df / EU 43e1cf add live grades in file order. The loaders
    // (43d640 / 43d630) start at the last column and work backwards.
    // Both hosts set 53-bit x87 precision (US 462364 / EU 4946f0);
    // the ranking total is rounded to binary32 only after the three adds.
    constexpr std::array saved_order{3, 1, 2, 0};
    const auto& order = sum_order == SumOrder::saved ? saved_order : judge_order;
    double sum = components[order[0]];
    for (std::size_t i = 1; i < order.size(); ++i) sum += components[order[i]];
    return static_cast<float>(sum);
}

std::size_t trick_score_place(std::span<const TrickRow> sorted_scores, float total) {
    const auto position = std::ranges::upper_bound(sorted_scores, total, std::greater{}, &TrickRow::total);
    return position - sorted_scores.begin() + 1;
}

RecordTop record_top(std::size_t count, std::size_t place) {
    // Timed US 45c809 / EU 45c6d9 and judged US 45b4a9 / EU 45b379
    // limit presentation, not the saved book.
    count = std::min(count, record_display_limit);
    return {count, place != 0 && place <= count ? place - 1 : count};
}

ReplayResultsScroll::ReplayResultsScroll(std::size_t rows, std::size_t visible, float pitch)
    : rows_(rows), visible_(visible), target_(rows > 15 ? rows - 15 : 0), pitch_(pitch) {
    // B/E 427061 and Main_Menu 10012810 force target zero and snap on
    // every refresh of a short table, regardless of the held keys.
    if (rows < 14) {
        whole_ = visible;
        position_ = double(visible) * pitch;
    }
}

void ReplayResultsScroll::poll(bool up, bool down) {
    if (rows_ < 14) return;

    // B/E 426828 → 423c90 polls Up before Down, even on entry. Unlike
    // the initial target, manual Down leaves one extra line at the bottom.
    // Releasing both keys retains the last target and signed speed.
    if (up) {
        speed_ = speed_ > 0 ? -10.f : speed_ * 1.1f;
        target_ = 0;
    }
    if (down) {
        speed_ = speed_ > 0 ? speed_ * 1.1f : 10.f;
        target_ = rows_ - 14;
    }
}

void ReplayResultsScroll::advance(std::int64_t cycles) {
    if (cycles <= 0 || rows_ < 14) return;

    // Main_Menu 10012920 / 100118c0: Paint uses the final speed for the
    // entire batch. Reversing direction leaves a dead band around zero.
    static const double threshold = 10 * std::pow(double(1.1f), 10);
    const double destination = double(visible_ + target_) * pitch_;
    if (position_ == destination || std::abs(speed_) < threshold) return;

    // Round elapsed time and then distance to float, not the accumulator.
    const float seconds = static_cast<float>(double(cycles) * .01f);
    const float distance = std::abs(speed_) * seconds;
    position_ = position_ < destination ? std::min(destination, position_ + distance)
                                        : std::max(destination, position_ - distance);
    const double progress = position_ / pitch_;
    whole_ = static_cast<std::size_t>(progress);
    fraction_ = static_cast<float>(progress - double(whole_));
}

float ReplayResultsScroll::y(std::size_t absolute_row) const {
    return static_cast<float>(double(visible_ + absolute_row) * pitch_ - position_);
}

float ReplayResultsScroll::alpha(std::size_t absolute_row) const {
    if (absolute_row < first() || absolute_row >= end()) return 0;
    // The entering row's alpha wins when only one row is in the slice.
    if (absolute_row == whole_) return fraction_;
    if (absolute_row == first() && whole_ >= visible_) return 1.f - fraction_;
    return 1;
}

std::string standings_clock(float seconds) {
    // B 45898a: x87 multiplies the stored float before truncation. Rounding
    // to a float at the product would turn the observed 01:52,37 into ,38.
    if (!(seconds >= 0 && seconds < 10000000.f)) return "-";
    const int ticks = int(double(seconds) * 100);
    return std::format("{:02}:{:02},{:02}", ticks / 6000, ticks / 100 % 60, ticks % 100);
}

std::string standings_points(float value) {
    // US 45b66c / EU 45b53c truncate to an integer before scaling back.
    // Integer zero has no sign, even for a negative grade below a hundredth.
    const auto hundredths = std::trunc(double(value) * 100.);
    if (hundredths == 0.) return "0";
    return std::format("{:.6g}", float(hundredths * .01f));
}

std::vector<TimeRow> read_times(const fs::path& file, SaveLiteralMode mode) {
    std::vector<TimeRow> rows;
    parse_table<TimeRow>(file, mode, [&](TimeRow&& row) { rows.push_back(std::move(row)); });
    return rows;
}

std::vector<TrickRow> read_scores(const fs::path& file, SaveLiteralMode mode) {
    std::vector<TrickRow> rows;
    parse_table<TrickRow>(file, mode, [&](TrickRow&& row) { rows.push_back(std::move(row)); });
    return rows;
}

std::string encode_times(std::span<const TimeRow> rows) { return encode_table(rows); }
std::string encode_scores(std::span<const TrickRow> rows) { return encode_table(rows); }

nlohmann::json inspect_scores(const fs::path& file) {
    using nlohmann::json;
    const bool tricks = resource_key(file.filename().string()).ends_with("_high_scores.txt");
    json records = json::array();
    if (tricks) {
        parse_table<TrickRow>(file, SaveLiteralMode::Windows, [&](const TrickRow& row) {
            records.push_back({{"rider", row.rider}, {"components", row.components}, {"light", row.light},
                               {"date", row.date}, {"total", row.total()}});
        });
    } else {
        struct InspectedTime {
            std::string rider, light, date;
            std::array<double, 3> times;
            bool has_replay;
        };
        parse_table<InspectedTime>(file, SaveLiteralMode::Windows, [&](const InspectedTime& row) {
            records.push_back({{"rider", row.rider}, {"times", row.times}, {"light", row.light},
                               {"date", row.date}, {"flag", static_cast<int>(row.has_replay)}});
        });
    }
    json report;
    report["format"] = tricks ? "High scores" : "High times";
    report["records"] = std::move(records);
    return report;
}
} // namespace boarder
