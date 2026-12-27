#pragma once

#include "config.hpp"
#include <array>
#include <filesystem>
#include <string>
#include <string_view>
#include <nlohmann/json_fwd.hpp>

namespace boarder {
class Installation;

// The menu and HUD share one byte-indexed font. Images are resolved only
// when requested, independently of whether the byte has a CHS entry.
class FrnkFont {
    std::array<float, 256> advances_, outer_bottoms_;
    std::string fallback_;
public:
    const float cell_width, cell_height;
    FrnkFont(const Installation& game, const std::vector<Setting>& defaults);
    float advance(unsigned char code) const { return advances_[code]; }
    float outer_bottom(unsigned char code) const { return outer_bottoms_[code]; }
    std::string texture(const Installation& game, unsigned char code) const;
};

// Lowercase basename only. Other DAT files include binary trajectories.
bool is_font_data(std::string_view filename_key);
// Inspect the named file only, never open paths supplied by the font.
nlohmann::json inspect_font_data(const std::filesystem::path& file);
} // namespace boarder
