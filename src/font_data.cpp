#include "font_data.hpp"
#include "config.hpp"
#include "installation.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>

namespace boarder {
namespace {
using nlohmann::json;

unsigned character_code(const fs::path& file, std::string_view text) {
    unsigned code;
    const auto end = text.data() + text.size();
    const auto [next, error] = std::from_chars(text.data(), end, code);
    if (error != std::errc{} || next != end || code > 255)
        throw std::runtime_error("Invalid font character code: " + file.string());
    return code;
}

float metric(const fs::path& file, const Setting& setting) {
    float value;
    const auto end = setting.value.data() + setting.value.size();
    const auto [next, error] = std::from_chars(setting.value.data(), end, value);
    if (error != std::errc{} || next != end || !std::isfinite(value))
        throw std::runtime_error("Invalid font metric " + setting.name + ": " + file.string());
    return value;
}

std::string_view reference(const fs::path& file, std::string_view font, const Setting& setting) {
    std::string_view name = setting.value;
    if (name.size() < 3 || name.front() != '"' || name.back() != '"')
        throw std::runtime_error("Expected quoted font reference: " + file.string());
    name = name.substr(1, name.size() - 2);
    const auto key = resource_key(name);
    // The shipped DATs name sibling files, including a four-digit glyph texture.
    if (key.starts_with(font)) {
        const auto suffix = std::string_view(key).substr(font.size());
        if ((setting.name == "default_object_file" && suffix == ".txt") ||
            (setting.name == "default_material_file" && suffix == ".mat")) return name;
        if (setting.name == "default_texture" && suffix.size() == 8 && suffix.ends_with(".tga")) {
            character_code(file, suffix.substr(0, 4));
            return name;
        }
    }
    throw std::runtime_error("Invalid font reference " + setting.name + ": " + file.string());
}

// SR_UIT.dll (US) 0x1000b580 registers the DAT fields for Sr_Plane_Font::Create.
json defaults(const fs::path& file, std::string_view font, const std::vector<Setting>& settings) {
    static constexpr std::string_view metrics[]{
        "default_ascent", "default_descent", "default_max_ascent", "default_max_descent",
        "default_width", "default_height", "default_depth", "default_base_x", "default_base_y", "default_base_z"
    };
    if (settings.size() != std::size(metrics) + 3)
        throw std::runtime_error("Expected font metrics and three references: " + file.string());
    auto values = json::object();
    for (const auto& setting : settings) {
        const auto& name = setting.name;
        if (values.contains(name)) throw std::runtime_error("Duplicate font setting: " + file.string());
        if (std::ranges::contains(metrics, name)) {
            const float value = metric(file, setting);
            if ((name == "default_width" || name == "default_height" || name == "default_depth") && value <= 0)
                throw std::runtime_error("Nonpositive font dimensions: " + file.string());
            values[name] = value;
        } else {
            values[name] = reference(file, font, setting);
        }
    }
    return values;
}

// Sr_Plane_Font::Create (0x1000c3f0) matches decimal CHS segments against
// 256 slots. Inspect just the width overrides present, not inferred defaults.
json characters(const fs::path& file, const std::vector<Setting>& settings) {
    std::array<bool, 256> seen{};
    if (settings.empty() || settings.size() > seen.size())
        throw std::runtime_error("Invalid font character count: " + file.string());
    auto entries = json::array();
    for (const auto& block : settings) {
        const auto code = character_code(file, block.name);
        if (seen[code]) throw std::runtime_error("Duplicate font character: " + file.string());
        seen[code] = true;
        if (block.children.size() != 1 || block.children.front().name != "width")
            throw std::runtime_error("Expected one font character width: " + file.string());
        const auto width = metric(file, block.children.front());
        if (width < 0) throw std::runtime_error("Negative font character width: " + file.string());
        entries.push_back({{"code", code}, {"width", width}});
    }
    return entries;
}
} // namespace

bool is_font_data(std::string_view key) {
    if (!key.ends_with(".dat") && !key.ends_with(".chs")) return false;
    const auto font = key.substr(0, key.size() - 4);
    return font == "frnk" || font == "chil" || font == "inci";
}

json inspect_font_data(const fs::path& file) {
    const auto key = resource_key(file.filename().string());
    if (!is_font_data(key)) throw std::runtime_error("Unrecognized font file: " + file.string());
    const auto length = fs::file_size(file);
    if (length > 64 * 1024) throw std::runtime_error("Font data too large: " + file.string());
    std::string source(length, '\0');
    std::ifstream input(file, std::ios::binary);
    if (!input.read(source.data(), length)) throw std::runtime_error("Cannot read font file: " + file.string());
    const auto settings = parse_settings(file, source);
    const auto font = std::string_view(key).substr(0, key.size() - 4);
    json report{{"font", font}};
    if (key.ends_with(".dat")) {
        report["format"] = "Font defaults";
        report["defaults"] = defaults(file, font, settings);
    } else {
        report["format"] = "Font character widths";
        report["characters"] = characters(file, settings);
        report["character_count"] = settings.size();
    }
    return report;
}
} // namespace boarder
