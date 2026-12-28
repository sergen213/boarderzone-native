#include "detail_menu.hpp"
#include "detail_settings.hpp"
#include "scenery_detail.hpp"
#include <QApplication>
#include <QSettings>
#include <QTemporaryDir>
#include <algorithm>
#include <iostream>
#include <utility>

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
    OriginalGraphics initial;
    initial.preset = GameDetail::high;
    initial.resolution = TextureResolution::medium;
    initial.depth = TextureDepth::true_color;
    save_original_graphics(preferences, initial);
    preferences.sync();
    const auto saved = [] { return read_original_graphics(QSettings("boarderzone-native", "viewer")); };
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
    auto expected = menu.settings();
    choose("ID_TEXTURE_RESOLUTION_SELECTION_MEDIUM");
    choose("ID_TEXTURE_DEPTH_SELECTION_24_BPP");
    const int compressed = index("ID_TEXTURE_DEPTH_SELECTION_COMPRESSED");
    require(menu.focus_bounds(compressed).isEmpty() && menu.choose(compressed) == Action::update &&
            menu.settings() == expected && saved() == initial, "Unchanged or unavailable choices wrote the draft");
    constexpr std::pair<std::string_view, TextureResolution> resolutions[] = {
        {"ID_TEXTURE_RESOLUTION_SELECTION_VERY_LOW", TextureResolution::very_low},
        {"ID_TEXTURE_RESOLUTION_SELECTION_LOW", TextureResolution::low},
        {"ID_TEXTURE_RESOLUTION_SELECTION_MEDIUM", TextureResolution::medium},
        {"ID_TEXTURE_RESOLUTION_SELECTION_HIGH", TextureResolution::high},
    };
    for (const auto& [id, value] : resolutions) {
        choose(id);
        expected.resolution = value;
        const auto persisted = saved();
        require(persisted == expected && original_course_quality(game, persisted).textures ==
                TextureChoice{value, TextureDepth::true_color}, "Resolution was not saved independently");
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
            const auto applied = original_course_quality(game, persisted);
            require(persisted == expected && applied.*quality == enabled &&
                    applied.player_snow_particles == defaults.player_snow_particles &&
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
    choose("ID_GRAPHICS_QUALITY_SELECTION_VERY_HIGH");
    require(saved() == draft, "Preset-only selection was saved before leaving the page");
    require(choose("ID_DISPLAY_AND_EFFECTS") == Action::modern && saved() == menu.settings(),
            "Opening native display controls did not save the pending preset");
    DetailMenu reopened(game, font, sprites, strings, preferences);
    require(reopened.initial_focus() == index("ID_GRAPHICS_QUALITY_SELECTION_VERY_HIGH"), "Wrong preset after reopening");
    require(reopened.choose(index(custom)) == Action::refocus && reopened.initial_focus() == index(configure),
            "Selecting Custom by keyboard did not focus Configure");
    require(reopened.settings() == draft && reopened.back() == Action::back && saved() == draft,
            "Backing out of Custom lost the saved draft or pending preset");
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
