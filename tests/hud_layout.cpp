#include "hud_layout.hpp"
#include <stdexcept>

using namespace boarder;

int main() {
    const auto font = parse_settings("frnk.dat", "default_width=42; default_height=42; default_base_y=46;");
    const auto settings = parse_settings("HUD_Config.txt", R"(
        bg_x_scale = 352; bg_y_scale = 80; bg_y_displace = 5;
        Player_Name_Pos = {30,96,0}; current_time_pos = {37,130,0};
        right_bar_texture = "Set\Panel.TGA"; left_bar_uv2 = {.875,.375,0};
        right_bar_uv1 = {.875,.25,0};
    )");
    const HudLayout custom(settings, font);
    if (custom.left.texture != "data/objects/hud/infobar128.tga" ||
        custom.right.texture != "data/objects/hud/set/panel.tga" ||
        custom.left.uv2 != glm::vec2(.875f, .375f) || custom.right.uv1 != glm::vec2(.875f, .25f) ||
        custom.right.uv2 != glm::vec2(0, .414f))
        throw std::runtime_error("Independent bar material and mirror coordinates were lost");
    if (custom.bar_size != glm::vec2(176, 40) || custom.bar_top(custom.current.y) != 82 ||
        custom.player_name != glm::vec2(30, 96) || custom.target != glm::vec2(998, 136))
        throw std::runtime_error("Partial config shifted the wrong readout or used full clip extents");
    const HudLayout hidden(parse_settings("HUD_Config.txt", "bg_enabled=0;"), font);
    if (hidden.backgrounds || hidden.speed_pitch() * 7 != 154 || hidden.clock_pitch() * 9 != 162)
        throw std::runtime_error("Disabling backplates disturbed the digit cells");
    // Stock FRNK advances: "1" 15, ":" 9, "0" 18. The punctuation
    // occupies a whole clock slot, not a nine-unit proportional slot.
    const float clock = custom.clock_pitch();
    if (custom.glyph_offset(15, clock) != -10.5f ||
        clock + custom.glyph_offset(9, clock) != 10.5f ||
        2 * clock + custom.glyph_offset(18, clock) != 24 ||
        custom.glyph_offset(9, 0) != 0 ||
        custom.glyph_offset(15, custom.speed_pitch()) != -6.5f)
        throw std::runtime_error("Clock punctuation or speed digits lost their cell centers");

    const HudLayout wide(settings, parse_settings("frnk.dat",
        "default_width=50; default_height=40; default_base_y=45;"));
    if (wide.glyph_offset(9, wide.clock_pitch()) != -3.5f ||
        wide.glyph_offset(15, wide.speed_pitch()) != -2.5f ||
        wide.bar_top(wide.current.y) != 82.5f)
        throw std::runtime_error("Custom font bounds changed the gap or rounded the strip center");
    for (auto source : {"bg_y_scale=0;", "player_pos_scale=-2;", "speed_pos={1,2};",
                        "right_bar_texture=\"../other.tga\";", "bg_enabled=invalid;"}) {
        try { HudLayout invalid(parse_settings("HUD_Config.txt", source), font); }
        catch (const std::runtime_error&) { continue; }
        throw std::runtime_error("Malformed HUD override accepted");
    }
}
