#pragma once

#include "world_config.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>

namespace boarder {
struct HudPrompt {
    std::string text;
    float start = 0, end = 0, start_z = 0, end_z = 0;

    // G 100a53bf..100a5420 / 100a559c..100a55ef in both editions.
    // A constant Z bypasses the animation and retains the creation scale.
    float scale(float local_time) const {
        if (start_z == end_z) return start_z;
        const double fraction = (double(local_time) - start) / (double(end) - start);
        return float(1 / ((1 - fraction) * start_z + fraction * end_z));
    }
};

struct HudPrompts {
    HudPrompt ready, go;
    float width = 0, height = 0, base_x = 0, base_y = 0;

    // Visibility comes from the timer, not the finish result. G 100a50f0
    // handles replay separately; in live play it owns two independent lines.
    // G 100a525a stores local_time after subtracting the display stagger.
    void draw(float local_time, bool show_ready, bool show_go, float canvas_width,
              float canvas_height, auto advance, auto sprite) const {
        if (!show_ready && !show_go) return;
        const float fit = std::min({1.f, canvas_width / 1024, canvas_height / 768});
        const auto line = [&](const HudPrompt& prompt, float gap, bool center) {
            if (prompt.text.empty()) return;
            const float scale = prompt.scale(local_time);
            // G 1012de40 (EU 1012dda0): center the outer line width and
            // the font's vertical min+max, not the bitmap's rectangle.
            // SR_UIT 1000ee50..1000f1fe: shift each cell by the gap before
            // extending the line, including the first. A backwards step moves
            // the minimum to the new maximum, leaving zero width.
            const float step = (width + base_x) * scale + gap;
            const float extent = center ? std::max(0.f, step * prompt.text.size()) : 0.f;
            float x = canvas_width / 2 + (gap - extent / 2) * fit;
            const float y = canvas_height / 2 - base_y * scale * fit * (center ? .5f : 1.f);
            for (unsigned char code : prompt.text) {
                const float offset = base_x + (width - advance(code)) / 2;
                sprite(code, x + offset * scale * fit, y, width * scale * fit, height * scale * fit);
                x += step * fit;
            }
        };
        // Get Ready is initially left-anchored (G 100a53b2, 1012dd30);
        // its animated path and both Go paths use the centered locator.
        if (show_ready) line(ready, -6, ready.start_z != ready.end_z);
        if (show_go) line(go, -11, true);
    }
};

// G 100a4a32..100a4d75: Player in Object_Classes.txt. Frnk.dat supplies
// the layout boxes; the 32-pixel glyph images aren't the logical cell size.
inline HudPrompts read_hud_prompts(const Settings& player, const Settings& font) {
    HudPrompts prompts{
        {text(player, "get_ready_text"), number(player, "get_ready_start_time"), number(player, "get_ready_end_time"),
         number(player, "get_ready_start_z"), number(player, "get_ready_end_z")},
        {text(player, "go_text"), number(player, "go_start_time"), number(player, "go_end_time"),
         number(player, "go_start_z"), number(player, "go_end_z")},
        number(font, "default_width"), number(font, "default_height"),
        number(font, "default_base_x"), number(font, "default_base_y")};
    if (prompts.width <= 0 || prompts.height <= 0) throw std::runtime_error("Invalid HUD font dimensions");
    for (const auto* prompt : {&prompts.ready, &prompts.go}) {
        if (prompt->start_z <= 0 || prompt->end_z <= 0 ||
            !std::isfinite(1 / prompt->start_z) || !std::isfinite(1 / prompt->end_z))
            throw std::runtime_error("Invalid HUD prompt depth");
    }
    return prompts;
}
} // namespace boarder
