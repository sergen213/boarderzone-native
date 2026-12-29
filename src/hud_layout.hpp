#pragma once

#include "world_config.hpp"
#include <string>

namespace boarder {
struct GlyphBounds;

// Height-based uniform scale. Extra width is usable space, not stretched art.
struct HudViewport {
    float pixels_per_unit, x, y;

    HudViewport(int width, int height, float scale, float min_height);
    glm::vec2 pixel(glm::vec2 point) const;
};

struct HudNotice {
    static constexpr float title_scale = 2;
    static constexpr float status_offset = 68;

    float first_row, height;
    float min_height() const { return first_row + height; }
    float top(float viewport_height) const;
};

enum class HudSpacing { proportional, clock, speed };

struct HudBar {
    std::string texture;
    glm::vec2 uv1, uv2;
};

// G 10043602–100440a3 registers these even without HUD_Config.txt.
// Side labels are anchored to their respective edge, not a stretched page.
struct HudLayout {
    bool backgrounds;
    float displacement, place_scale;
    glm::vec2 bar_size;
    HudBar left, right;
    glm::vec2 player_name, record_name, speed, current, target, gap, place;
    glm::vec2 instructions, result, record, status;
    glm::vec2 cell;
    float baseline;

    HudLayout(const Settings& config, const Settings& font);
    float bar_top(float anchor_y, float text_scale = 1) const;
    float fixed_pitch(HudSpacing spacing, float scale) const;
    float glyph_offset(const GlyphBounds& bounds, HudSpacing spacing, float scale) const;
    HudNotice notice(bool trick, bool multiple_ghosts, bool title, bool status) const;
};
} // namespace boarder
