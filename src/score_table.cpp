#include "score_table.hpp"
#include "installation.hpp"
#include "legacy_text.hpp"
#include "save_data.hpp"
#include "trajectory.hpp"

#include <algorithm>
#include <charconv>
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

std::string read_text(std::istream& input) {
    std::string bytes;
    if ((input >> std::ws).get() != '"' || !std::getline(input, bytes, '"') || input.eof())
        throw std::runtime_error("Invalid quoted score field");
    return bytes.empty() ? std::string{} : decode_player_text(bytes);
}

// Keep decimal times as doubles for the existing inspector, but read game
// clocks directly into binary32. Both consumers visit the file only once.
template<class Row>
void parse_table(const fs::path& file, auto consume) {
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
    while ((input >> std::ws).peek() != '}') {
        Row row;
        row.rider = read_text(input);
        if constexpr (requires { row.times; }) {
            for (auto& time : row.times) number(time);
        } else {
            for (auto i : judge_order) number(row.components[i]);
            row.sum_order = TrickRow::SumOrder::saved;
            if (!std::isfinite(row.total())) throw std::runtime_error("Invalid score total");
        }
        delimiter(',');
        row.light = read_text(input);
        delimiter(',');
        row.date = read_text(input);
        bool more = take_comma();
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
        if (!more) break;
    }
    delimiter('}');
    if (!(input >> std::ws).eof()) throw std::runtime_error("Trailing score data");
}

void append_text(std::string& out, std::string_view text) {
    out += '"';
    while (!text.empty()) {
        const auto c = take_latin1_byte(text);
        if (c < 32 || c == 127 || c == '"') throw std::runtime_error("Invalid character in score field");
        if (out.size() >= table_limit) throw std::runtime_error("Score table too large");
        out += static_cast<char>(c);
    }
    out += '"';
}

void append_number(std::string& out, float value) {
    if (!std::isfinite(value)) throw std::runtime_error("Invalid score number");
    char buffer[32];
    const auto [end, error] = std::to_chars(buffer, buffer + sizeof buffer, value, std::chars_format::general, 6);
    if (error != std::errc{}) throw std::runtime_error("Cannot encode score number");
    out += ',';
    out.append(buffer, end);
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
    constexpr std::array saved_order{3, 1, 2, 0};
    long double sum = 0;
    for (auto i : sum_order == SumOrder::saved ? saved_order : judge_order) sum += components[i];
    return static_cast<float>(sum);
}

std::size_t trick_score_place(std::span<const TrickRow> sorted_scores, float total) {
    const auto position = std::ranges::upper_bound(sorted_scores, total, std::greater{}, &TrickRow::total);
    return position - sorted_scores.begin() + 1;
}

TrickTopWindow trick_top_window(std::size_t count, std::size_t place, std::size_t visible) {
    // US 45b4a9 / EU 45b379 limit presentation, not the saved book.
    count = std::min(count, std::size_t{100});
    const bool selected = place != 0 && place <= count;
    const auto first = selected && place > visible ? place - visible : 0;
    const auto end = std::min(count, first + visible);
    return {first, end, selected ? place - 1 - first : end - first};
}

std::string standings_clock(float seconds) {
    // B 45898a: x87 multiplies the stored float before truncation. Rounding
    // to a float at the product would turn the observed 01:52,37 into ,38.
    if (!(seconds >= 0 && seconds < 10000000.f)) return "-";
    const int ticks = int(double(seconds) * 100);
    return std::format("{:02}:{:02},{:02}", ticks / 6000, ticks / 100 % 60, ticks % 100);
}

std::vector<TimeRow> read_times(const fs::path& file) {
    std::vector<TimeRow> rows;
    parse_table<TimeRow>(file, [&](TimeRow&& row) { rows.push_back(std::move(row)); });
    return rows;
}

std::vector<TrickRow> read_scores(const fs::path& file) {
    std::vector<TrickRow> rows;
    parse_table<TrickRow>(file, [&](TrickRow&& row) { rows.push_back(std::move(row)); });
    return rows;
}

std::string encode_times(std::span<const TimeRow> rows) { return encode_table(rows); }
std::string encode_scores(std::span<const TrickRow> rows) { return encode_table(rows); }

nlohmann::json inspect_scores(const fs::path& file) {
    using nlohmann::json;
    const bool tricks = resource_key(file.filename().string()).ends_with("_high_scores.txt");
    json records = json::array();
    if (tricks) {
        parse_table<TrickRow>(file, [&](const TrickRow& row) {
            records.push_back({{"rider", row.rider}, {"components", row.components}, {"light", row.light},
                               {"date", row.date}, {"total", row.total()}});
        });
    } else {
        struct InspectedTime {
            std::string rider, light, date;
            std::array<double, 3> times;
            bool has_replay;
        };
        parse_table<InspectedTime>(file, [&](const InspectedTime& row) {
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
