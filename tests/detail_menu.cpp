#include "detail_menu.hpp"
#include "detail_settings.hpp"
#include "scenery_detail.hpp"
#include <QApplication>
#include <QSettings>
#include <QTemporaryDir>
#include <algorithm>
#include <iostream>

namespace {
using namespace boarder;
using Action = DetailMenu::Action;

void require(bool ok, const char* message) {
    if (!ok) throw std::logic_error(message);
}

void check_installation(const fs::path& root) {
    Installation game(root);
    const auto strings = menu_strings(game);
    MenuSprites sprites;
    MenuFont font(game, {});
    QSettings preferences("boarderzone-native", "viewer");
    DetailMenu menu(game, font, sprites, strings, read_original_graphics(preferences));
    const auto index = [&](std::string_view id) {
        const auto& controls = menu.page().controls;
        const auto it = std::ranges::find(controls, id, &MenuSelectionControl::id);
        if (it == controls.end()) throw std::logic_error("Missing control: " + std::string(id));
        return int(it - controls.begin());
    };
    const auto choose = [&](std::string_view id) {
        const int i = index(id);
        const auto bounds = menu.focus_bounds(i);
        if (bounds.isEmpty() || menu.hit(bounds.center()) != i) throw std::logic_error("Unreachable: " + std::string(id));
        return menu.choose(i);
    };
    constexpr auto configure = "ID_OPTIONS_GRAPHICS_ADVANCED";
    constexpr auto custom = "ID_GRAPHICS_QUALITY_SELECTION_CUSTOM";
    choose("ID_GRAPHICS_QUALITY_SELECTION_LOW");
    require(menu.focus_bounds(index(configure)).isEmpty() && menu.choose(index(configure)) == Action::update,
            "Low preset allowed custom edits");
    require(original_course_quality(game, menu.settings()).preset == GameDetail::low, "Low preset did not reach course");
    const auto custom_point = menu.focus_bounds(index(custom)).center();
    require(menu.hit(custom_point) == index(custom) && menu.choose(menu.hit(custom_point)) == Action::refocus &&
            menu.initial_focus() == index(configure), "Clicking Custom did not move focus to Configure");
    require(menu.hit(custom_point) == index(custom), "The focus change moved the Custom hit target");
    require(menu.choose(menu.initial_focus()) == Action::page, "Enter after clicking Custom did not open Configure");
    const auto defaults = original_course_quality(game, menu.settings());
    choose("ID_TEXTURE_RESOLUTION_SELECTION_VERY_LOW");
    choose("ID_TEXTURE_RESOLUTION_SELECTION_HIGH");
    choose("ID_TEXTURE_DEPTH_SELECTION_8_BPP");
    choose("ID_TEXTURE_DEPTH_SELECTION_16_BPP");
    require(original_course_quality(game, menu.settings()).textures == TextureChoice{TextureResolution::high, TextureDepth::high_color},
            "Depth changed the selected resolution");
    choose("ID_TEXTURE_DEPTH_SELECTION_24_BPP");
    const int compressed = index("ID_TEXTURE_DEPTH_SELECTION_COMPRESSED");
    require(menu.focus_bounds(compressed).isEmpty() && menu.choose(compressed) == Action::update &&
            menu.settings().depth == TextureDepth::true_color, "Unavailable texture format replaced valid choice");
    choose("ID_SNOWBOARD_TRAIL_CHECK_BOX");
    choose("ID_PLAYER_SHADOWS_CHECK_BOX");
    choose("ID_PLAYER_LIT_CHECK_BOX");
    choose("ID_VOLUMETRIC_SHADOWS_CHECK_BOX");
    choose("ID_SNOWFLAKES_LIT_CHECK_BOX");
    const auto selected = original_course_quality(game, menu.settings());
    require(selected.player_shadow != defaults.player_shadow && selected.player_lit != defaults.player_lit &&
            selected.player_trail != defaults.player_trail && selected.volumetric_shadows != defaults.volumetric_shadows &&
            selected.snowflakes_lit != defaults.snowflakes_lit && selected.player_snow_particles == defaults.player_snow_particles,
            "Custom checkboxes affected unrelated settings");
    require(choose("ID_BACK") == Action::page && menu.initial_focus() == index(configure), "Lost focus on return");
    const auto draft = menu.settings();
    const int custom_focus = menu.navigate(menu.initial_focus(), 0, -1);
    require(custom_focus == index(custom) && menu.choose(custom_focus) == Action::update &&
            menu.settings() == draft, "Re-selecting Custom ran its focus callback");
    require(menu.navigate(custom_focus, 0, 1) == index(configure), "Configure unreachable by keyboard");
    require(choose(configure) == Action::page && menu.back() == Action::page &&
            menu.initial_focus() == index(configure), "Keyboard Back did not restore Configure focus");
    choose("ID_GRAPHICS_QUALITY_SELECTION_VERY_HIGH");
    require(choose("ID_DISPLAY_AND_EFFECTS") == Action::modern, "Cannot reach native display controls");
    save_original_graphics(preferences, menu.settings());
    DetailMenu reopened(game, font, sprites, strings, read_original_graphics(preferences));
    require(reopened.initial_focus() == index("ID_GRAPHICS_QUALITY_SELECTION_VERY_HIGH"), "Wrong preset after reopening");
    require(reopened.choose(index(custom)) == Action::refocus && reopened.initial_focus() == index(configure),
            "Selecting Custom by keyboard did not focus Configure");
    require(reopened.settings() == draft && reopened.back() == Action::back, "Lost unsaved Custom edits when switching presets");
}
} // namespace

int main(int argc, char** argv) try {
    QApplication app(argc, argv);
    QTemporaryDir work;
    if (!work.isValid() || argc != 2) return 1;
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, work.path());
    auto root = fs::canonical(argv[1]);
    if (!fs::is_directory(root)) {
        root = fs::path(work.path().toStdString()) / "Game";
        import_game(argv[1], root, {});
    }
    check_installation(root);
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
