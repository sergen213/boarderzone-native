#pragma once

#include "world_config.hpp"
#include <string>

namespace boarder {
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
    float bar_top(float anchor_y) const;
    float clock_pitch() const { return cell.x - 24; }
    float speed_pitch() const { return cell.x - 20; }
    float glyph_offset(float advance, float pitch) const {
        // SR_UIT 1000ee50–1000f0b9: center the CHS width in the DAT cell,
        // then apply the gap before each fixed glyph, including the first.
        return pitch ? pitch - (cell.x + advance) * .5f : 0;
    }
};
} // namespace boarder
