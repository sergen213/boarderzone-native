#include "hud_layout.hpp"
#include "installation.hpp"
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
} // namespace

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
      baseline(number(font, "default_base_y")) {
    if (!(bar_size.x > 0 && bar_size.y > 0 && place_scale > 0))
        throw std::runtime_error("Invalid HUD bar or race position scale");
    if (clock_pitch() <= 0 || cell.y <= 0)
        throw std::runtime_error("Invalid FRNK HUD cell dimensions");
}

float HudLayout::bar_top(float anchor_y) const {
    // G 10044a5a–10044b6f: the font's vertical bounds sum, not
    // the glyph texture height, displaces the center of the strip.
    return anchor_y - (baseline + bar_size.y) * .5f - displacement;
}
} // namespace boarder
