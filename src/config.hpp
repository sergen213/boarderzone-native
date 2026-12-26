#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace boarder {
// Preserve repeated blocks and field order. Values keep their original spelling.
struct Setting {
    std::string name;
    std::string value;
    std::vector<Setting> children;
    // Byte ranges in the unmodified source: an assignment's value or a
    // complete block including its optional semicolon, end exclusive.
    std::uint32_t begin = 0, end = 0;
};
std::vector<Setting> parse_settings(const std::filesystem::path& file, std::string_view source);
std::vector<Setting> read_settings(const std::filesystem::path& file);
} // namespace boarder
