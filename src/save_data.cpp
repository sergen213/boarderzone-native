#include "save_data.hpp"
#include "grandma_literal.hpp"
#include "installation.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <nlohmann/json.hpp>

namespace boarder {
// No code page is recorded. Map each legacy byte to its Latin-1 code
// point so player names can be represented in JSON and written back.
std::string decode_player_text(std::string_view value) {
    if (value.empty()) throw std::runtime_error("Empty save string");
    std::string result;
    result.reserve(value.size());
    for (unsigned char c : value) {
        if (c < 32 || c == 127) throw std::runtime_error("Control character in save string");
        if (c < 128) result += static_cast<char>(c);
        else {
            result += static_cast<char>(0xc0 | (c >> 6));
            result += static_cast<char>(0x80 | (c & 63));
        }
    }
    return result;
}

namespace {
using nlohmann::json;

// BoarderZ 0x43a3bf..0x43a4c8 assigns a decimal slot starting at zero.
// The index stores the digits alone, not a path (0x44e121, 0x44e860).
std::optional<std::int32_t> slot_number(std::string_view digits) {
    if (digits.empty() || digits.front() < '0' || digits.front() > '9' ||
        (digits.size() > 1 && digits.front() == '0')) return {};
    std::int32_t number;
    const auto end = digits.data() + digits.size();
    const auto [next, error] = std::from_chars(digits.data(), end, number);
    if (error != std::errc{} || next != end) return {};
    return number;
}

std::optional<std::int32_t> slot_file(std::string_view key) {
    constexpr std::string_view prefix = "savegame_", suffix = ".sav";
    if (!key.starts_with(prefix) || !key.ends_with(suffix)) return {};
    return slot_number(key.substr(prefix.size(), key.size() - prefix.size() - suffix.size()));
}

class Reader {
    const fs::path& file_;
    std::string_view remaining_;
    SaveLiteralMode mode_;
    std::string_view whitespace_ = " \t\r\n";

    [[noreturn]] void fail(const char* reason) const {
        throw std::runtime_error(file_.string() + ": " + reason);
    }
    void space() {
        remaining_.remove_prefix(std::min(remaining_.size(), remaining_.find_first_not_of(whitespace_)));
    }
    bool consume(char c) {
        space();
        if (!remaining_.starts_with(c)) return false;
        remaining_.remove_prefix(1);
        return true;
    }
    void expect(char c) {
        if (!consume(c)) fail("Missing save data delimiter");
    }
    void version(bool windows_index) {
        space();
        constexpr auto reason = "Expected save version 005";
        if (remaining_.size() < 4 || !whitespace_.contains(remaining_[3])) fail(reason);
        const auto token = remaining_.substr(0, 3);
        if (token != "005") {
            if (windows_index && token >= "000" && token <= "004")
                throw UnsupportedSaveIndexVersion(file_.string() + ": " + reason);
            fail(reason);
        }
        remaining_.remove_prefix(3);
    }
    char escaped_byte() {
        if (remaining_.empty()) fail("Unterminated save escape");
        const char byte = remaining_.front();
        remaining_.remove_prefix(1);
        return grandma_escaped_byte(byte, [&] {
            return remaining_.empty() ? -1 : static_cast<unsigned char>(remaining_.front());
        }, [&] { remaining_.remove_prefix(1); });
    }
    // Windows fields use Grandma Get_Literal; native snapshots through v3
    // used raw backslashes. Convert while the unescaped bytes are in scope.
    auto literal(auto convert) {
        expect('"');
        const std::string_view delimiters = mode_ == SaveLiteralMode::Windows ? "\"\\" : "\"";
        auto end = remaining_.find_first_of(delimiters);
        if (end == remaining_.npos) fail("Unterminated save string");
        if (remaining_[end] == '"') {
            const auto value = remaining_.substr(0, end);
            remaining_.remove_prefix(end + 1);
            return convert(value);
        }
        std::string value(remaining_.substr(0, end));
        do {
            remaining_.remove_prefix(end + 1);
            value += escaped_byte();
            end = remaining_.find_first_of(delimiters);
            if (end == remaining_.npos) fail("Unterminated save string");
            value.append(remaining_.substr(0, end));
        } while (remaining_[end] != '"');
        remaining_.remove_prefix(end + 1);
        return convert(std::string_view(value));
    }
    std::string text() { return literal(decode_player_text); }
    template<class T> T number() {
        expect(',');
        space();
        // Formatted Windows extraction accepts a leading plus; from_chars does not.
        if (mode_ == SaveLiteralMode::Windows && remaining_.starts_with('+')) {
            remaining_.remove_prefix(1);
            if (remaining_.starts_with('-')) fail("Invalid save number");
        }
        T value;
        const auto [next, error] = std::from_chars(remaining_.data(), remaining_.data() + remaining_.size(), value);
        if (error != std::errc{}) fail("Invalid save number");
        remaining_.remove_prefix(next - remaining_.data());
        return value;
    }
    json list(auto record) {
        expect('{');
        json result = json::array();
        if (consume('}')) return result;
        do {
            if (result.size() == save_record_limit) fail("Too many save records");
            result.push_back(record());
        } while (consume(','));
        expect('}');
        return result;
    }
    json standings() {
        const auto points = number<std::int32_t>();
        const auto club = number<std::int32_t>();
        if (club < 1 || club > 3) fail("Invalid club number");
        return {{"points", points}, {"club", club}};
    }
    // 0x44e35e..0x44e492 / 0x44e4fc..0x44e5df: identical pairs for
    // championship, ramp and halfpipe (selector at 0x436206, 0x437a1e).
    json player(bool human) {
        json result;
        result["name"] = text();
        expect(',');
        result["character"] = text();
        expect(',');
        result["board"] = text();
        result["championship"] = standings();
        result["ramp"] = standings();
        result["halfpipe"] = standings();
        if (human) {
            result["championship"]["races"] = number<std::uint32_t>();
            // Second unsigned counter is saved and restored, but its purpose
            // is not established. Do not interpret it as wins or completion.
            result["additional_counter"] = number<std::uint32_t>();
            result["ramp"]["events"] = number<std::uint32_t>();
            result["halfpipe"]["events"] = number<std::uint32_t>();
        } else {
            const auto rating = number<float>();
            if (!std::isfinite(rating)) fail("Non-finite CPU rating");
            result["rating"] = rating;
        }
        return result;
    }
public:
    Reader(const fs::path& file, std::string_view source, SaveLiteralMode mode)
        : file_(file), remaining_(source), mode_(mode) {}

    json inspect(std::string_view key) {
        json report;
        const auto slot = slot_file(key);
        const bool player_index = key == "saved_players.txt";
        const bool windows_text = mode_ == SaveLiteralMode::Windows && (slot || player_index);
        // Formatted extraction and Grandma Match skip the classic ASCII whitespace.
        if (windows_text) whitespace_ = " \t\r\n\v\f";
        if (slot) {
            version(false);
            expect('{');
            report = {{"format", "Championship save"}, {"version", "005"}, {"slot", *slot}};
            report["human"] = player(true);
            expect('}');
            report["cpu_players"] = list([&] { return player(false); });
        } else if (player_index) {
            version(windows_text);
            report = {{"format", "Saved players"}, {"version", "005"}};
            std::set<std::int32_t> slots;
            report["players"] = list([&] {
                const auto id = literal(slot_number);
                if (!id || !slots.insert(*id).second) fail("Invalid or duplicate save slot");
                expect(',');
                return json{{"slot", *id}, {"name", text()}};
            });
        } else if (key == "arcade_player.txt") {
            // B 41887e: an empty Arcade name means use the selected character.
            auto name = literal([](std::string_view value) {
                return value.empty() ? std::string{} : decode_player_text(value);
            });
            report = {{"format", "Arcade player"}, {"name", std::move(name)}};
        } else if (key == "control_config.txt") {
            space();
            const auto device = remaining_.substr(0, remaining_.find_first_of(" \t\r\n"));
            if (device != "Keyboard" && device != "Mouse" && device != "Joystick")
                fail("Unrecognized control device");
            remaining_.remove_prefix(device.size());
            report = {{"format", "Control device"}, {"device", device}};
        } else {
            report["format"] = key == "available_boards.txt" ? "Board availability" : "Level availability";
            report["entries"] = list([&] {
                auto id = text();
                expect(',');
                const bool available = consume('1');
                if (!available) expect('0');
                return json{{"id", std::move(id)}, {"available", available}};
            });
        }
        space();
        // Both opens are in text mode: US 44c94e / 44eb33, EU 44c93e / 44eb23.
        // Ctrl-Z is EOF, but it cannot stand in for a missing field or delimiter.
        if (!remaining_.empty() && !(windows_text && remaining_.starts_with('\x1a')))
            fail("Trailing save data");
        return report;
    }
};
} // namespace

bool is_save_data(std::string_view key) {
    return key == "saved_players.txt" || key == "arcade_player.txt" || key == "control_config.txt" ||
           key == "available_boards.txt" || key == "available_levels.txt" || slot_file(key).has_value();
}

json inspect_save_data(const fs::path& file, SaveLiteralMode mode) {
    const auto key = resource_key(file.filename().string());
    if (!is_save_data(key)) throw std::runtime_error("Unrecognized save file: " + file.string());
    const auto length = fs::file_size(file);
    if (length > save_byte_limit) throw std::runtime_error("Save file too large: " + file.string());
    std::string source(length, '\0');
    std::ifstream input(file, std::ios::binary);
    if (!input.read(source.data(), length)) throw std::runtime_error("Cannot read save file: " + file.string());
    return Reader(file, source, mode).inspect(key);
}

std::optional<std::string> indexed_player_name(const fs::path& index, const fs::path& slot) {
    const auto number = slot_file(resource_key(slot.filename().string()));
    if (!number) throw std::runtime_error("Expected a numbered championship save");
    // B 44ec3c..67 reads the first string into a temporary, discarded at
    // 44eded. It keeps the name from the selected Saved_Players row.
    auto data = inspect_save_data(index);
    for (auto& row : data.at("players"))
        if (row.at("slot") == *number) return std::move(row.at("name").get_ref<std::string&>());
    return {};
}
} // namespace boarder
