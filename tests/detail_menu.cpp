#include "detail_menu.hpp"
#include "detail_arguments.hpp"
#include "detail_settings.hpp"
#include "graphics_menu.hpp"
#include "scenery_detail.hpp"
#include <QApplication>
#include <QSettings>
#include <QTemporaryDir>
#include <algorithm>
#include <iostream>
#include <tuple>
#include <utility>

namespace {
using namespace boarder;
using Action = DetailMenu::Action;

void require(bool ok, const char* message) {
    if (!ok) throw std::logic_error(message);
}

auto effects(const CourseQuality& quality) {
    return std::tie(quality.textures, quality.visibility_width, quality.ground_detail, quality.enable_fog,
                    quality.enable_texturing, quality.snowflake_amount, quality.snowflakes_lit, quality.player_lit,
                    quality.player_shadow, quality.player_trail, quality.player_snow_particles,
                    quality.volumetric_shadows, quality.ai_lit, quality.ai_trail, quality.ai_shadow,
                    quality.ai_particles, quality.system_resource_mipmaps);
}

void check_installation(const fs::path& root) {
    Installation game(root);
    const auto strings = menu_strings(game);
    MenuSprites sprites;
    MenuFont font(game, {});
    QSettings preferences("boarderzone-native", "viewer");
    OriginalGraphics initial;
    initial.preset = GameDetail::custom;
    initial.resolution = TextureResolution::high;
    initial.depth = TextureDepth::true_color;
    save_original_graphics(preferences, initial);
    preferences.sync();
    const auto saved = [] { return read_original_graphics(QSettings("boarderzone-native", "viewer")); };
    const auto course = [&] {
        const auto args = live_graphics_arguments();
        const auto detail = args.indexOf("--game-detail");
        if (detail < 0 || detail + 1 == args.size()) throw std::logic_error("Ride has no graphics detail");
        return original_course_quality(game, parse_detail_argument(args.at(detail + 1).toStdString()));
    };
    DetailMenu menu(game, font, sprites, strings, preferences);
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
    constexpr struct Preset {
        std::string_view id, resolution_id;
        GameDetail value;
    } presets[] = {
        {"ID_GRAPHICS_QUALITY_SELECTION_STANDARD", "ID_TEXTURE_RESOLUTION_SELECTION_LOW", GameDetail::standard},
        {"ID_GRAPHICS_QUALITY_SELECTION_HIGH", "ID_TEXTURE_RESOLUTION_SELECTION_MEDIUM", GameDetail::high},
        {"ID_GRAPHICS_QUALITY_SELECTION_VERY_HIGH", "ID_TEXTURE_RESOLUTION_SELECTION_MEDIUM", GameDetail::very_high},
        {"ID_GRAPHICS_QUALITY_SELECTION_LOW", "ID_TEXTURE_RESOLUTION_SELECTION_VERY_LOW", GameDetail::low},
    };
    for (const auto& preset : presets) {
        choose(preset.id);
        require(menu.focus_bounds(index(configure)).isEmpty() && menu.choose(index(configure)) == Action::update,
                "Named preset allowed custom edits");
        const auto active = course();
        require(active.preset == preset.value, "Named preset did not reach the course");
        const auto custom_point = menu.focus_bounds(index(custom)).center();
        require(menu.hit(custom_point) == index(custom) && menu.choose(menu.hit(custom_point)) == Action::refocus &&
                menu.initial_focus() == index(configure), "Clicking Custom did not move focus to Configure");
        require(menu.hit(custom_point) == index(custom), "The focus change moved the Custom hit target");
        require(menu.choose(menu.initial_focus()) == Action::page, "Enter after clicking Custom did not open Configure");
        const auto inherited = course();
        require(inherited.preset == GameDetail::custom && effects(inherited) == effects(active),
                "The course lost settings on switching from a named preset to Custom");
        const auto selection = saved();
        require(menu.initial_focus() == index(preset.resolution_id), "Configure did not focus the inherited resolution");
        choose(preset.resolution_id);
        choose("ID_TEXTURE_DEPTH_SELECTION_16_BPP");
        require(menu.settings() == selection && saved() == selection,
                "Clicking inherited texture choices changed the active settings");
        if (preset.value != GameDetail::low) require(menu.back() == Action::page, "Cannot return to Graphics");
    }
    const auto defaults = course();
    require(defaults.textures == TextureChoice{TextureResolution::very_low, TextureDepth::high_color} &&
            defaults.visibility_width == 200 && !defaults.player_shadow && !defaults.snowflakes_lit &&
            !defaults.player_snow_particles, "Low settings were not retained by Custom");
    auto expected = menu.settings();
    const int compressed = index("ID_TEXTURE_DEPTH_SELECTION_COMPRESSED");
    require(menu.focus_bounds(compressed).isEmpty() && menu.choose(compressed) == Action::update &&
            menu.settings() == expected && saved() == expected, "An unavailable choice changed the active settings");
    constexpr std::pair<std::string_view, TextureResolution> resolutions[] = {
        {"ID_TEXTURE_RESOLUTION_SELECTION_LOW", TextureResolution::low},
        {"ID_TEXTURE_RESOLUTION_SELECTION_VERY_LOW", TextureResolution::very_low},
        {"ID_TEXTURE_RESOLUTION_SELECTION_MEDIUM", TextureResolution::medium},
        {"ID_TEXTURE_RESOLUTION_SELECTION_HIGH", TextureResolution::high},
    };
    for (const auto& [id, value] : resolutions) {
        choose(id);
        expected.resolution = value;
        const auto persisted = saved();
        require(persisted == expected && original_course_quality(game, persisted).textures ==
                TextureChoice{value, TextureDepth::high_color}, "Resolution was not saved independently");
    }
    constexpr std::pair<std::string_view, TextureDepth> depths[] = {
        {"ID_TEXTURE_DEPTH_SELECTION_8_BPP", TextureDepth::indexed},
        {"ID_TEXTURE_DEPTH_SELECTION_16_BPP", TextureDepth::high_color},
        {"ID_TEXTURE_DEPTH_SELECTION_24_BPP", TextureDepth::true_color},
    };
    for (const auto& [id, value] : depths) {
        choose(id);
        expected.depth = value;
        const auto persisted = saved();
        require(persisted == expected && original_course_quality(game, persisted).textures ==
                TextureChoice{TextureResolution::high, value}, "Depth was not saved independently");
    }
    constexpr struct Checkbox {
        std::string_view id;
        std::optional<bool> OriginalGraphics::*setting;
        bool CourseQuality::*quality;
    } checkboxes[] = {
        {"ID_SNOWFLAKES_LIT_CHECK_BOX", &OriginalGraphics::snowflakes_lit, &CourseQuality::snowflakes_lit},
        {"ID_SNOWBOARD_TRAIL_CHECK_BOX", &OriginalGraphics::player_trail, &CourseQuality::player_trail},
        {"ID_PLAYER_SHADOWS_CHECK_BOX", &OriginalGraphics::player_shadow, &CourseQuality::player_shadow},
        {"ID_VOLUMETRIC_SHADOWS_CHECK_BOX", &OriginalGraphics::volumetric_shadows, &CourseQuality::volumetric_shadows},
        {"ID_PLAYER_LIT_CHECK_BOX", &OriginalGraphics::player_lit, &CourseQuality::player_lit},
    };
    for (const auto& [id, setting, quality] : checkboxes) {
        for (bool enabled : {!(defaults.*quality), defaults.*quality}) {
            choose(id);
            expected.*setting = enabled;
            const auto persisted = saved();
            const auto applied = course();
            require(persisted == expected && applied.*quality == enabled &&
                    applied.player_snow_particles == defaults.player_snow_particles &&
                    applied.snowflake_amount == defaults.snowflake_amount &&
                    applied.visibility_width == defaults.visibility_width &&
                    applied.enable_fog == defaults.enable_fog, "Checkbox did not save only its own flag");
        }
    }
    require(choose("ID_BACK") == Action::page && menu.initial_focus() == index(configure), "Lost focus on return");
    const auto draft = menu.settings();
    const int custom_focus = menu.navigate(menu.initial_focus(), 0, -1);
    require(custom_focus == index(custom) && menu.choose(custom_focus) == Action::update &&
            menu.settings() == draft, "Re-selecting Custom ran its focus callback");
    require(menu.navigate(custom_focus, 0, 1) == index(configure), "Configure unreachable by keyboard");
    require(choose(configure) == Action::page && menu.back() == Action::page &&
            menu.initial_focus() == index(configure), "Keyboard Back did not restore Configure focus");
    require(choose("ID_DISPLAY_AND_EFFECTS") == Action::modern && saved() == draft,
            "Opening native display controls changed original detail");
    const auto configured = course();
    DetailMenu reopened(game, font, sprites, strings, preferences);
    require(reopened.initial_focus() == index(custom), "Reopening Graphics lost the Custom selection");
    require(reopened.choose(index(configure)) == Action::page && reopened.settings() == draft &&
            reopened.back() == Action::page && reopened.back() == Action::back && saved() == draft,
            "Reopening Custom lost the inherited base or configured choices");
    const auto after_reopen = course();
    require(after_reopen.preset == GameDetail::custom && effects(after_reopen) == effects(configured),
            "Reopening Graphics changed the course settings");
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
