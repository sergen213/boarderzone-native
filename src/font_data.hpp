#pragma once

#include "config.hpp"
#include <array>
#include <filesystem>
#include <string>
#include <string_view>
#include <nlohmann/json_fwd.hpp>

namespace boarder {
class Installation;

struct GlyphBounds {
    float left, top, right, bottom;

    float width() const { return right - left; }
    float height() const { return bottom - top; }
};

// The menu and HUD share one byte-indexed font. Images are resolved only
// when requested, independently of whether the byte has a CHS entry.
class FrnkFont {
    std::array<GlyphBounds, 256> outer_bounds_;
    std::string fallback_;
public:
    const float cell_width, cell_height;
    FrnkFont(const Installation& game, const std::vector<Setting>& defaults);
    const GlyphBounds& outer_bounds(unsigned char code) const { return outer_bounds_[code]; }
    float advance(unsigned char code) const { return outer_bounds(code).width(); }
    float outer_bottom(unsigned char code) const { return outer_bounds(code).bottom; }
    std::string texture(const Installation& game, unsigned char code) const;
};

// Lowercase basename only. Other DAT files include binary trajectories.
bool is_font_data(std::string_view filename_key);
// Inspect the named file only, never open paths supplied by the font.
nlohmann::json inspect_font_data(const std::filesystem::path& file);
} // namespace boarder
