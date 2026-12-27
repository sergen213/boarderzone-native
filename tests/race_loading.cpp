#include "arcade.hpp"
#include "menu_art.hpp"
#include "race_menu.hpp"
#include <QApplication>
#include <QFile>
#include <QKeyEvent>
#include <QSettings>
#include <QTemporaryDir>
#include <algorithm>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;

void require(bool valid, const char* message) {
    if (!valid) throw std::runtime_error(message);
}

void captions() {
    const MenuStrings strings{{"TEXT_ID_LOADING", "Loading"}, {"TEXT_ID_GET_READY_FOR", "Ready for"},
                              {"TEXT_ID_PRACTISE", "Practice"}, {"TEXT_ID_Practice_Tracks_Easy", "Practice Track"},
                              {"TEXT_ID_Forest_Halfpipe_Easy", "Forest Pipe"}, {"TEXT_ID_Alpine_Ramp_Easy", "Alpine Air"},
                              {"TEXT_ID_Village_Tracks_Hard", "Rooftops"}};
    for (auto [course, name] : {std::pair{"practice/tracks/easy", "Practice Track"},
                                {"forest/halfpipe", "Forest Pipe"}, {"alpine/ramp", "Alpine Air"},
                                {"village/tracks/hard", "Rooftops"}}) {
        auto page = race_loading(strings, std::string("data/levels/") + course + "/resource_config.txt", "TEXT_ID_PRACTISE");
        require(page.location == std::string("Loading ") + name && page.event == "Ready for Practice",
                "Wrong location or event label on the race handoff");
    }
    const auto missing = race_loading(strings, "data/levels/forest/tracks/easy/resource_config.txt", "absent");
    require(missing.location == "Loading " && missing.event == "Ready for ", "Missing caption leaked a text identifier");
    const MenuStrings localized{{"TEXT_ID_GET_READY_FOR", ""}, {"TEXT_ID_RACE", "Course"}};
    const auto empty = race_loading(localized, "data/levels/village/tracks/easy/resource_config.txt", "TEXT_ID_RACE");
    require(empty.event == " Course", "An empty translated prefix must keep the separating space");
}

void rider_names(const fs::path& work) {
    for (const auto& [edition, practice_name] : {std::pair{"Boarder Zone", "Craig"},
                                                 {"Supreme Snowboarding", "Keith"}}) {
        const auto root = work / edition;
        fs::create_directories(root / "Saved_Data");
        std::ofstream(root / "boarderzone-edition.txt") << edition << '\n';
        std::ofstream(root / "Saved_Data" / "Arcade_Player.txt") << "\"My Arcade Rider\"\n";
        const Installation game(root);
        require(solo_rider_name(game, CourseMode::Practice, "Keith") == practice_name,
                "Practice HUD must use the edition's Keith label, not the saved Arcade name");
        require(solo_rider_name(game, CourseMode::Practice, "Akiko") == "Akiko",
                "Practice HUD changed a rider without an edition alias");
        require(arcade_name(game, "Keith") == "My Arcade Rider",
                "Arcade lost its authored name for Keith");
    }
}

void tile(const fs::path& path, unsigned char red) {
    fs::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary);
    const unsigned char image[]{0,0,2, 0,0,0,0,0, 0,0,0,0, 2,0,2,0,24,32,
                                0,0,red, 0,0,red, 0,0,red, 0,0,red};
    file.write(reinterpret_cast<const char*>(image), sizeof(image));
    require(bool(file), "Cannot write loading artwork fixture");
}

void installed(const fs::path& root, const fs::path& work, const char* capture) {
    const Installation game(root);
    const auto strings = menu_captions(game);
    MenuFont font(game, {});
    MenuSprites sprites;
    QSettings prefs("boarderzone-native", "viewer");
    for (const auto& [action, event] : {std::pair{"ID_ARCADE_RACE_SEQUENCE", "TEXT_ID_RACE"},
                                       {"ID_ARCADE_TIME_ATTACK_SEQUENCE", "TEXT_ID_TIME_ATTACK"},
                                       {"ID_ARCADE_HALF_PIPE_SEQUENCE", "TEXT_ID_HALF_PIPE"},
                                       {"ID_ARCADE_STADIUM_RAMP_SEQUENCE", "TEXT_ID_RAMP"}}) {
        prefs.setValue("originalMenu/name", "A");
        RaceMenu menu(game, root, font, sprites, strings, action, false);
        const auto page = menu.loading();
        require(page.event == strings.at("TEXT_ID_GET_READY_FOR") + " " + strings.at(event) &&
                page.location != strings.at("TEXT_ID_LOADING") + " ", "Arcade event lost its selected event or course");
        const bool clear = std::string_view(action) == "ID_ARCADE_RACE_SEQUENCE";
        if (clear) {
            require(menu.choose(menu.initial_focus()) == RaceMenu::Action::page, "Missing Arcade rider page");
            const auto& controls = menu.page().controls;
            const auto field = std::ranges::find(controls, std::string_view("ID_ARCADE_PLAYER_NAME"), &MenuSelectionControl::id);
            require(field != controls.end(), "Missing Arcade name field");
            menu.choose(int(field - controls.begin()));
            QKeyEvent erase(QEvent::KeyPress, Qt::Key_Backspace, Qt::NoModifier);
            require(menu.edit(erase) == RaceMenu::KeyAction::typed, "Arcade name could not be cleared");
        }
        const auto args = menu.arguments();
        const auto expected = clear ? "Your Name" : "A";
        require(args.value(args.indexOf("--name") + 1) == expected &&
                prefs.value("originalMenu/name").toString() == expected, "Arcade name lost on save or launch");
    }
    RaceMenu practice(game, root, font, sprites, strings, "ID_PRACTISE_MENU_SEQUENCE", false);
    const auto launch = practice.loading();
    require(launch.location == strings.at("TEXT_ID_LOADING") + " " + strings.at("TEXT_ID_Practice_Tracks_Easy") &&
            launch.event == strings.at("TEXT_ID_GET_READY_FOR") + " " + strings.at("TEXT_ID_PRACTISE"),
            "Practice selection used a different course or event for the loading picture");
    const auto picture = race_loading_picture(game, font, launch);
    const auto blank = race_loading_picture(game, font, {launch.course, {}, {}});
    for (int band : {250, 300}) {
        int marked = 0;
        for (int y = band; y < band + 50; ++y) for (int x = 200; x < 1024; ++x)
            marked += picture.pixel(x, y) != blank.pixel(x, y);
        require(marked > 100, "Loading caption did not reach its text band");
    }
    if (capture) {
        QFile target(QFile::decodeName(capture));
        require(target.open(QIODevice::WriteOnly | QIODevice::NewOnly) && picture.save(&target, "PNG"),
                "Cannot save private loading capture");
    }

    const auto overlay = work / "overlay";
    for (int slot = 0; slot < 12; ++slot)
        tile(overlay / "data/general/loading" / ("load" + std::to_string(slot) + ".tga"), 10 + slot);
    tile(overlay / "data/levels/forest/ramp/easy/load6.tga", 240);
    const Installation modded(root, {overlay});
    const auto custom = race_loading_picture(modded, font, {"data/levels/forest/ramp/resource_config.txt", {}, {}});
    for (int slot = 0; slot < 12; ++slot) {
        const auto sample = custom.pixel(128 + (slot % 4) * 256, 128 + (slot / 4) * 256);
        const auto red = unsigned(slot == 6 ? 240 : 10 + slot);
        require(sample == (0xff000000u | (red << 16)), "Local override changed a neighboring loading tile or row");
    }
}
} // namespace

int main(int argc, char** argv) try {
    QApplication app(argc, argv);
    QTemporaryDir temporary;
    if (!temporary.isValid() || (argc != 2 && argc != 3)) return 1;
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, temporary.path());
    const fs::path work(temporary.path().toStdString());
    auto root = fs::canonical(argv[1]);
    if (!fs::is_directory(root)) {
        import_game(root, work / "Game", {});
        root = work / "Game";
    }
    captions();
    rider_names(work);
    installed(root, work, argc == 3 ? argv[2] : nullptr);
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
