#include "career.hpp"
#include "legacy_text.hpp"
#include "save_data.hpp"

#include <charconv>
#include <cmath>
#include <set>
#include <stdexcept>
#include <string_view>
#include <nlohmann/json.hpp>

namespace boarder {
namespace {
using nlohmann::json;

CareerPlayer take_player(json& row) {
    CareerPlayer player;
    player.name = std::move(row.at("name").get_ref<std::string&>());
    player.character = std::move(row.at("character").get_ref<std::string&>());
    player.board = std::move(row.at("board").get_ref<std::string&>());
    auto standing = [&](const char* discipline) {
        const auto& entry = row.at(discipline);
        return ClubStanding{entry.at("points").get<int>(), entry.at("club").get<int>()};
    };
    player.standings = {standing("championship"), standing("ramp"), standing("halfpipe")};
    if (row.contains("rating")) player.rating = row.at("rating").get<float>();
    return player;
}

void append_text(std::string& out, std::string_view text, CareerFormat format) {
    if (text.empty()) throw std::runtime_error("Empty save string");
    out += '"';
    while (!text.empty()) {
        const auto c = take_latin1_byte(text);
        if (c < 32 || c == 127) throw std::runtime_error("Invalid character in save string");
        const bool escape = c == '"' || c == '\\';
        // B 44e371 streams raw names, so even text Get_Literal can read
        // escaped would become ambiguous the next time Windows saves it.
        if (escape && format == CareerFormat::Windows005)
            throw std::runtime_error("Windows export cannot preserve quotes or backslashes in rider or equipment names.");
        if (out.size() > save_byte_limit - (escape ? 2 : 1)) throw std::runtime_error("Save file too large");
        if (escape) out += '\\';
        out += static_cast<char>(c);
    }
    out += '"';
}

void append_number(std::string& out, auto value) {
    char buffer[32];
    const auto [end, error] = std::to_chars(buffer, buffer + sizeof buffer, value);
    if (error != std::errc{}) throw std::runtime_error("Cannot encode save number");
    out.append(buffer, end);
}

void append_player(std::string& out, const CareerPlayer& player, CareerFormat format) {
    append_text(out, player.name, format);
    out += ',';
    append_text(out, player.character, format);
    out += ',';
    append_text(out, player.board, format);
    for (const auto& [points, club] : player.standings) {
        if (club < 1 || club > 3) throw std::runtime_error("Invalid club number");
        out += ',';
        append_number(out, points);
        out += ',';
        append_number(out, club);
    }
}

// BoarderZ 0x44e0ba and 0x44e4ae: both lists are flat, tab-indented,
// with commas only between records and Windows text-mode line endings.
void append_list(std::string& out, const auto& records, auto append_record) {
    if (records.size() > save_record_limit) throw std::runtime_error("Too many save records");
    out += "{\r\n";
    for (std::size_t i = 0; i < records.size(); ++i) {
        out += '\t';
        append_record(records[i]);
        if (i + 1 < records.size()) out += ',';
        out += "\r\n";
    }
    out += "}\r\n";
    if (out.size() > save_byte_limit) throw std::runtime_error("Save file too large");
}

Career load_career(const std::filesystem::path& file, SaveLiteralMode mode) {
    auto data = inspect_save_data(file, mode);
    if (!data.contains("human")) throw std::runtime_error("Not a championship save: " + file.string());
    auto& human = data.at("human");
    Career career;
    career.human = take_player(human);
    career.completed = {human.at("championship").at("races").get<std::uint32_t>(),
                        human.at("additional_counter").get<std::uint32_t>(),
                        human.at("ramp").at("events").get<std::uint32_t>(),
                        human.at("halfpipe").at("events").get<std::uint32_t>()};
    auto& opponents = data.at("cpu_players");
    career.opponents.reserve(opponents.size());
    for (auto& row : opponents) career.opponents.push_back(take_player(row));
    return career;
}
} // namespace

Career read_career(const std::filesystem::path& file) {
    return load_career(file, SaveLiteralMode::Windows);
}

Career read_legacy_native_career(const std::filesystem::path& file) {
    return load_career(file, SaveLiteralMode::LegacyNative);
}

std::string encode_career(const Career& career, CareerFormat format) {
    // B 44ee06..44eeb8 expects the first CPU name immediately after '{'.
    if (format == CareerFormat::Windows005 && career.opponents.empty())
        throw std::runtime_error("A Windows championship save needs an opponent roster.");
    if (career.human.rating != 0 || std::signbit(career.human.rating))
        throw std::runtime_error("Cannot save a CPU rating for the human player");
    std::string out = "005 {\r\n\t";
    append_player(out, career.human, format);
    for (auto counter : career.completed) {
        out += ',';
        append_number(out, counter);
    }
    out += "\r\n}\r\n";
    append_list(out, career.opponents, [&](const CareerPlayer& player) {
        if (!std::isfinite(player.rating)) throw std::runtime_error("Non-finite CPU rating");
        append_player(out, player, format);
        out += ',';
        // Only Windows exports round; native snapshots must resume exactly.
        if (format == CareerFormat::Windows005) append_windows_float(out, player.rating);
        else append_number(out, player.rating);
    });
    return out;
}

std::string encode_player_index(const std::vector<std::pair<int, std::string>>& slots) {
    std::string out = "005 ";
    std::set<int> seen;
    append_list(out, slots, [&](const auto& entry) {
        const auto& [slot, name] = entry;
        if (slot < 0 || !seen.insert(slot).second) throw std::runtime_error("Invalid or duplicate save slot");
        out += '"';
        append_number(out, slot);
        out += "\",";
        append_text(out, name, CareerFormat::NativeSnapshot);
    });
    return out;
}
} // namespace boarder
