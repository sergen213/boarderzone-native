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
#include <initializer_list>
#include <iostream>
#include <iterator>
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

void race_choices(const fs::path& fixture, const fs::path& overlay, MenuFont& font, MenuSprites& sprites,
                  const MenuStrings& strings) {
    const Installation stock(fixture);
    const auto alter_page = [&](std::string_view page, std::initializer_list<std::string_view> ids) {
        const auto key = "supreme/main_menu/main_menu/" + std::string(page) + ".txt";
        std::ifstream input(stock.require(key), std::ios::binary);
        std::string contents(std::istreambuf_iterator<char>{input}, {});
        for (const auto id : ids) {
            const auto at = contents.find('"' + std::string(id) + '"');
            require(at != std::string::npos, "Missing stock race control in fixture");
            contents.insert(at + 1 + id.size(), "_EXTRA");
        }
        const auto path = overlay / key;
        fs::create_directories(path.parent_path());
        std::ofstream output(path, std::ios::binary);
        output << contents;
        require(bool(output), "Cannot write modified race menu page");
    };
    alter_page("id_arcade_choose_track", {"ID_ENVIRONMENT_SELECTION_ENVIRONMENT_2", "ID_TRACK_SELECTION_TRACK_1",
                                         "ID_DAYTIME_SELECTION_NIGHT"});
    alter_page("id_arcade_choose_board", {"ID_STANCE_SELECTION_REGULAR"});
    alter_page("id_arcade_attack_settings", {"ID_GHOST_PLAYER_0_ENABLED_CHECK_BOX"});
    alter_page("id_hall_of_fame_choose_track", {"ID_HALL_OF_FAME_TRACK_SELECTION_TRACK_1"});
    // Defaults are save data, not overlay assets. Keep the imported spelling
    // if this private game already has a Defaults.txt.
    const auto saved = stock.files().find("saved_data/defaults.txt");
    const auto defaults = saved == stock.files().end() ? fixture / "saved_data/defaults.txt" : saved->second;
    fs::create_directories(defaults.parent_path());
    {
        std::ofstream output(defaults);
        output << "default_level=\"ID_TRACK_SELECTION_TRACK_2\";\n"
                  "default_stance=\"ID_STANCE_SELECTION_GOOFY\";\n"
                  "available_tracks=3;\nattack_players=1;\nguide=0;\n";
        output.close();
        require(bool(output), "Cannot write race menu defaults fixture");
    }
    const auto save = stock.files().find("saved_data/arcade_player.txt");
    const auto arcade_player = save == stock.files().end() ? defaults.parent_path() / "Arcade_Player.txt" : save->second;
    if (save != stock.files().end()) fs::remove(arcade_player);
    const Installation game(fixture, {overlay});
    QSettings prefs("boarderzone-native", "viewer");
    prefs.remove("originalMenu");

    const auto control = [](const RaceMenu& menu, std::string_view id) {
        const auto& controls = menu.page().controls;
        const auto found = std::ranges::find(controls, id, &MenuSelectionControl::id);
        require(found != controls.end(), "Missing race control in regression fixture");
        return int(found - controls.begin());
    };
    const auto inactive = [&](RaceMenu& menu, std::string_view id) {
        const int index = control(menu, id);
        require(menu.hit(menu.focus_bounds(index).center()) != index && menu.choose(index) == RaceMenu::Action::update,
                "An unknown or locked race option received input");
    };
    const auto forward = [&](RaceMenu& menu) { return menu.choose(control(menu, "ID_OK")); };

    RaceMenu attack(game, fixture, font, sprites, strings, "ID_ARCADE_TIME_ATTACK_SEQUENCE", true);
    attack.choose(control(attack, "ID_ENVIRONMENT_SELECTION_ENVIRONMENT_3"));
    attack.choose(control(attack, "ID_DAYTIME_SELECTION_SUNSET"));
    inactive(attack, "ID_ENVIRONMENT_SELECTION_ENVIRONMENT_2_EXTRA");
    inactive(attack, "ID_TRACK_SELECTION_TRACK_1_EXTRA");
    inactive(attack, "ID_TRACK_SELECTION_TRACK_3");
    inactive(attack, "ID_DAYTIME_SELECTION_NIGHT_EXTRA");
    require(attack.loading().course == "data/levels/village/tracks/medium/resource_config.txt",
            "An unknown radio ID or locked track replaced the active course");
    require(forward(attack) == RaceMenu::Action::page && forward(attack) == RaceMenu::Action::page,
            "Cannot reach Arcade equipment");
    inactive(attack, "ID_STANCE_SELECTION_REGULAR_EXTRA");
    require(forward(attack) == RaceMenu::Action::page, "Cannot reach ghost options");
    inactive(attack, "ID_GHOST_PLAYER_0_ENABLED_CHECK_BOX_EXTRA");
    attack.choose(control(attack, "ID_GHOST_PLAYER_4_ENABLED_CHECK_BOX"));
    attack.choose(control(attack, "ID_GUIDE_RIDER_ENABLED_CHECK_BOX"));
    require(forward(attack) == RaceMenu::Action::play, "Cannot launch Time Attack");
    const auto args = attack.arguments();
    require(args.contains("--goofy") && args.value(args.indexOf("--weather") + 1) == "sunset",
            "An unknown option replaced the live stance or daytime");
    require(prefs.value("originalMenu/ghosts").toUInt() == 17 && prefs.value("originalMenu/guide").toBool(),
            "A malformed ghost ID changed a numbered replay slot or the independent guide");
    const auto name = [](const QStringList& arguments) { return arguments.value(arguments.indexOf("--name") + 1); };
    require(name(args) == "Player" && !prefs.contains("originalMenu/name"),
            "First launch must use Player without writing a new nickname preference");

    std::ofstream(arcade_player) << R"("")";
    const Installation saved_name(fixture, {overlay});
    prefs.setValue("originalMenu/character", "Keith");
    RaceMenu untouched(saved_name, fixture, font, sprites, strings, "ID_ARCADE_TIME_ATTACK_SEQUENCE", true);
    require(name(untouched.arguments()) == "Keith" && !prefs.contains("originalMenu/name"),
            "An untouched empty Arcade save must use the character ID, not Your Name or Craig");

    std::ofstream(arcade_player) << "invalid";
    prefs.setValue("originalMenu/name", QStringLiteral("Zoë"));
    RaceMenu copied(saved_name, fixture, font, sprites, strings, "ID_ARCADE_TIME_ATTACK_SEQUENCE", true);
    require(name(copied.arguments()) == QStringLiteral("Zoë"),
            "A malformed installed Arcade name replaced a valid native preference");

    RaceMenu hall(game, fixture, font, sprites, strings, "ID_HALL_OF_FAME_SEQUENCE", true);
    hall.choose(control(hall, "ID_HALL_OF_FAME_TRACK_SELECTION_TRACK_2"));
    inactive(hall, "ID_HALL_OF_FAME_TRACK_SELECTION_TRACK_1_EXTRA");
    require(forward(hall) == RaceMenu::Action::page && prefs.value("originalMenu/hallTrack").toUInt() == 2,
            "Hall of Fame used the race unlock mask or accepted a suffixed track ID");
}

void installed(const fs::path& root, const fs::path& fixture, const fs::path& work, const char* capture) {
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
    if (root != fixture) import_game(root, fixture, {});
    race_choices(fixture, work / "race-options", font, sprites, strings);
}
} // namespace

int main(int argc, char** argv) try {
    QApplication app(argc, argv);
    QTemporaryDir temporary;
    if (!temporary.isValid() || (argc != 2 && argc != 3)) return 1;
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, temporary.path());
    const fs::path work(temporary.path().toStdString());
    const auto fixture = work / "Game";
    auto root = fs::canonical(argv[1]);
    if (!fs::is_directory(root)) {
        import_game(root, fixture, {});
        root = fixture;
    }
    captions();
    rider_names(work);
    installed(root, fixture, work, argc == 3 ? argv[2] : nullptr);
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
