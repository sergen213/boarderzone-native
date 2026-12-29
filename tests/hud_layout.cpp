#include "hud_layout.hpp"
#include "font_data.hpp"
#include <algorithm>
#include <stdexcept>

using namespace boarder;

namespace {
void display_geometry(const HudLayout& hud) {
    const auto notice = hud.notice(true, false, true, true);
    constexpr int height = 720;
    for (int width : {900, 960, 1152, 1280, 1680, 2560}) {
        const HudViewport viewport(width, height, 1, 384);
        const auto left = viewport.pixel({0, 0});
        const auto right = viewport.pixel({viewport.x, 0});
        const auto middle = viewport.pixel({viewport.x / 2, 0});
        const auto size = viewport.pixel(hud.cell);
        if (left.x != 0 || right.x != width || middle.x != width / 2 || size.x != size.y || size.y != 39)
            throw std::runtime_error("Display aspect changed the HUD font proportions or screen anchors");

        const HudViewport enlarged(width, height, 2, std::max(384.f, notice.min_height()));
        const auto top = notice.top(enlarged.y);
        const auto title = enlarged.pixel({enlarged.x / 2, top});
        const auto last_row = enlarged.pixel({enlarged.x / 2, top + notice.status_offset + hud.cell.y});
        if (title.y < enlarged.pixel({0, 324}).y || last_row.y >= height || last_row.x != width / 2)
            throw std::runtime_error("Enlarged HUD clipped or overlapped the finish notice after a trick");
    }
    const HudViewport classic(1024, 768, 1, std::max(384.f, notice.min_height()));
    if (notice.top(classic.y) != 352 || classic.pixel({classic.x / 2, classic.y / 2}) != glm::vec2(512, 384))
        throw std::runtime_error("Fitting enlarged HUD notices moved the original 4:3 HUD");
}
} // namespace

int main() {
    const auto font = parse_settings("frnk.dat", "default_width=42; default_height=42; default_base_y=46;");
    display_geometry(HudLayout({}, font));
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
    using enum HudSpacing;
    if (hidden.backgrounds || hidden.fixed_pitch(speed, 1) * 7 != 154 || hidden.fixed_pitch(clock, 1) * 9 != 162)
        throw std::runtime_error("Disabling backplates disturbed the digit cells");
    // Stock FRNK advances: "1" 15, ":" 9, "0" 18. The punctuation
    // occupies a whole clock slot, not a nine-unit proportional slot.
    const GlyphBounds one{0, 4, 15, 38}, colon{0, 4, 9, 38}, zero{0, 4, 18, 38};
    const float pitch = custom.fixed_pitch(clock, 1);
    if (custom.glyph_offset(one, clock, 1) != -10.5f ||
        pitch + custom.glyph_offset(colon, clock, 1) != 10.5f ||
        2 * pitch + custom.glyph_offset(zero, clock, 1) != 24 ||
        custom.glyph_offset(colon, proportional, 1) != 0 ||
        custom.glyph_offset(one, speed, 1) != -6.5f)
        throw std::runtime_error("Clock punctuation or speed digits lost their cell centers");

    const HudLayout wide(settings, parse_settings("frnk.dat",
        "default_width=50; default_height=40; default_base_y=45;"));
    const GlyphBounds shifted{-3, 7, 15, 31};
    if (wide.glyph_offset(shifted, proportional, 1.5f) != 4.5f ||
        wide.glyph_offset(shifted, clock, 1.5f) != 2.25f ||
        wide.glyph_offset(shifted, speed, 1.5f) != 6.25f ||
        wide.fixed_pitch(clock, 1.5f) != 51 || wide.fixed_pitch(speed, 1.5f) != 55)
        throw std::runtime_error("Custom font bearings or text scale changed authored numeric spacing");
    if (wide.bar_top(wide.current.y) != 82.5f || wide.bar_top(wide.current.y, .5f) != 93.75f)
        throw std::runtime_error("Font baseline did not scale independently of the backplate");

    const HudLayout narrow(settings, parse_settings("frnk.dat", "default_width=24; default_height=24;"));
    if (narrow.fixed_pitch(clock, 1) != 0 || narrow.glyph_offset(one, clock, 1) != -19.5f ||
        narrow.fixed_pitch(clock, .5f) != -12)
        throw std::runtime_error("An overlapping custom numeric cell reverted to proportional spacing");
    for (auto source : {"bg_y_scale=0;", "player_pos_scale=-2;", "speed_pos={1,2};",
                        "right_bar_texture=\"../other.tga\";", "bg_enabled=invalid;"}) {
        try { HudLayout invalid(parse_settings("HUD_Config.txt", source), font); }
        catch (const std::runtime_error&) { continue; }
        throw std::runtime_error("Malformed HUD override accepted");
    }
}
