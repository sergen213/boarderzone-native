#include "font_data.hpp"
#include "installation.hpp"
#include "world_config.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <format>
#include <fstream>
#include <stdexcept>
#include <string>
#include <utility>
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
// 256 slots. Keep authored overrides and inheritance sentinels in the report.
json characters(const fs::path& file, const std::vector<Setting>& settings) {
    std::array<bool, 256> seen{};
    if (settings.empty() || settings.size() > seen.size())
        throw std::runtime_error("Invalid font character count: " + file.string());
    auto entries = json::array();
    for (const auto& block : settings) {
        const auto code = character_code(file, block.name);
        if (seen[code]) throw std::runtime_error("Duplicate font character: " + file.string());
        seen[code] = true;
        if (block.children.empty()) throw std::runtime_error("Expected font character metrics: " + file.string());
        json entry{{"code", code}};
        for (const auto& field : block.children) {
            static constexpr std::string_view metrics[]{"ascent", "descent", "max_ascent", "max_descent",
                "width", "height", "depth", "base_x", "base_y", "base_z"};
            if (!std::ranges::contains(metrics, field.name) || entry.contains(field.name))
                throw std::runtime_error("Invalid font character metric: " + file.string());
            entry[field.name] = metric(file, field);
        }
        entries.push_back(std::move(entry));
    }
    return entries;
}
} // namespace

FrnkFont::FrnkFont(const Installation& game, const Settings& defaults)
    : fallback_("data/fonts/frnk/" + resource_key(text(defaults, "default_texture"))),
      cell_width(number(defaults, "default_width")), cell_height(number(defaults, "default_height")) {
    if (!(cell_width > 0 && cell_width <= 128 && cell_height > 0 && cell_height <= 128))
        throw std::runtime_error("Invalid FRNK font cell");

    const auto& file = game.require("data/fonts/frnk/frnk.chs");
    // SR_UIT 1000c2c0: the inner texture rectangle is always [0, cell].
    const GlyphBounds default_outer{-number(defaults, "default_base_x", 0),
                                    number(defaults, "default_base_y", 0) - cell_height,
                                    cell_width, cell_height};
    const float default_width = default_outer.width(), default_height = default_outer.height();
    if (!(default_width >= 0 && default_width <= 128))
        throw std::runtime_error("Invalid FRNK default advance");

    // SR_UIT 1000cd56..1000cde2 walks forward only. Gaps, including the
    // tail after the last segment, copy the original floating-point bounds.
    unsigned next = 0;
    for (const auto& segment : read_settings(file)) {
        const auto code = character_code(file, segment.name);
        if (code < next) break;
        if (!segment.value.empty()) throw std::runtime_error("Expected a FRNK character block");
        std::fill(outer_bounds_.begin() + next, outer_bounds_.begin() + code, default_outer);

        // SR_UIT 1000d230 converts the outer maxima first. An explicit base
        // Y is measured from that converted bottom, not from the DAT cell.
        const float width = number(segment.children, "width", -1);
        const float height = number(segment.children, "height", -1);
        const float base_x = number(segment.children, "base_x", -1);
        const float base_y = number(segment.children, "base_y", -1);
        const float right = std::trunc(width > -1 ? width : default_width);
        const float bottom = std::trunc(height > -1 ? height : default_height);
        const GlyphBounds bounds{std::trunc(base_x > -1 ? -base_x : default_outer.left),
                                 std::trunc(base_y > -1 ? base_y - bottom : default_outer.top),
                                 right, bottom};
        const float advance = bounds.width();
        if (!(advance >= 0 && advance <= 128))
            throw std::runtime_error("Invalid FRNK advance: " + segment.name);
        outer_bounds_[code] = bounds;
        next = code + 1;
    }
    std::fill(outer_bounds_.begin() + next, outer_bounds_.end(), default_outer);
}

std::string FrnkFont::texture(const Installation& game, unsigned char code) const {
    auto key = std::format("data/fonts/frnk/frnk{:04}.tga", unsigned(code));
    if (!game.files().contains(key)) return fallback_;
    return key;
}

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
