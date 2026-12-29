#include "hud_layout.hpp"
#include "font_data.hpp"
#include "installation.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace boarder {
namespace {
glm::vec2 point(const Settings& config, std::string_view field, float x, float y) {
    return vector3(config, field, {x, y, 0});
}

HudBar read_bar(const Settings& config, const std::string& side, bool mirror) {
    const auto file = text(config, side + "_bar_texture", "infobar128.tga");
    return {"data/objects/hud/" + resource_key(file),
            point(config, side + "_bar_uv1", mirror ? 1.f : 0.f, 0),
            point(config, side + "_bar_uv2", mirror ? 0.f : 1.f, .414f)};
}

float fixed_gap(HudSpacing spacing) {
    return spacing == HudSpacing::clock ? -24.f : -20.f;
}
} // namespace

HudViewport::HudViewport(int width, int height, float scale, float min_height)
    : pixels_per_unit(std::min({height * scale / 768.f, width / 512.f, height / min_height})),
      x(width / pixels_per_unit), y(height / pixels_per_unit) {}

glm::vec2 HudViewport::pixel(glm::vec2 point) const {
    // Snap both sprite edges so they cover the same rows on GL and Vulkan.
    return glm::round(point * pixels_per_unit);
}

float HudNotice::top(float viewport_height) const {
    return std::clamp(viewport_height / 2 - 32, first_row, std::max(first_row, viewport_height - height));
}

HudLayout::HudLayout(const Settings& config, const Settings& font)
    : backgrounds(number(config, "bg_enabled", 1) != 0),
      displacement(number(config, "bg_y_displace", 4)),
      place_scale(number(config, "player_pos_scale", 2.4f)),
      bar_size(number(config, "bg_x_scale", 400) / 2, number(config, "bg_y_scale", 70.48f) / 2),
      left(read_bar(config, "left", false)), right(read_bar(config, "right", true)),
      player_name(point(config, "player_name_pos", 26, 104)),
      record_name(point(config, "record_name_pos", 988, 104)),
      speed(point(config, "speed_pos", 36, 260)),
      current(point(config, "current_time_pos", 36, 136)),
      target(point(config, "record_time_pos", 998, 136)),
      gap(point(config, "time_difference_pos", 36, 168)),
      place(point(config, "player_position_ctr", 512, 100)),
      instructions(point(config, "replay_instr_ctr", 512, 750)),
      result(point(config, "human_time_pos", 200, 60)),
      record(point(config, "human_time_2_pos", 200, 90)),
      status(point(config, "replay_status_pos", 30, 100)),
      cell(number(font, "default_width"), number(font, "default_height")),
      baseline(number(font, "default_base_y", 0)) {
    if (!(bar_size.x > 0 && bar_size.y > 0 && place_scale > 0))
        throw std::runtime_error("Invalid HUD bar or race position scale");
    if (!(cell.x > 0 && cell.y > 0))
        throw std::runtime_error("Invalid FRNK HUD cell dimensions");
}

float HudLayout::bar_top(float anchor_y, float text_scale) const {
    // G 1012dff0 measures the default glyph's inner maximum Y plus
    // its outer minimum Y (the DAT base Y), multiplied by the text scale.
    return anchor_y - (baseline * text_scale + bar_size.y) * .5f - displacement;
}

float HudLayout::fixed_pitch(HudSpacing spacing, float scale) const {
    return cell.x * scale + fixed_gap(spacing);
}

float HudLayout::glyph_offset(const GlyphBounds& bounds, HudSpacing spacing, float scale) const {
    // UIT 10007740 aligns the outer left edge to the pen. SR_UIT 1000ee50
    // replaces that edge in fixed mode using the two right endpoints, then
    // 1000f06e adds the gap after scaling, including on the first glyph.
    if (spacing == HudSpacing::proportional) return -bounds.left * scale;
    return (cell.x - bounds.right) * .5f * scale + fixed_gap(spacing);
}

HudNotice HudLayout::notice(bool trick, bool multiple_ghosts, bool title, bool status) const {
    const float first_row = multiple_ghosts ? 384.f : trick ? 324.f : 264.f;
    // Reserve the full raster cells, including a lower margin, before
    // choosing scale. At high UI scale the status used to start off-screen
    // below a trick caption, in both paused rides and trick events' results.
    const float height = std::max(title ? HudNotice::title_scale * cell.y : 0.f,
                                  status ? HudNotice::status_offset + cell.y : 0.f);
    return {first_row, height > 0 ? height + 8 : 0};
}
} // namespace boarder
