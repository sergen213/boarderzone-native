#include "arcade.hpp"
#include "menu_art.hpp"
#include "menu_progress.hpp"
#include "menu_view.hpp"
#include "race_field.hpp"
#include "race_menu.hpp"
#include <QApplication>
#include <QFile>
#include <QKeyEvent>
#include <QSettings>
#include <QTemporaryDir>
#include <QWidget>
#include <algorithm>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <iterator>
#include <nlohmann/json.hpp>
#include <optional>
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

int control(const RaceMenu& menu, std::string_view id) {
    const auto& controls = menu.page().controls;
    const auto found = std::ranges::find(controls, id, &MenuSelectionControl::id);
    require(found != controls.end(), "Missing race control");
    return int(found - controls.begin());
}

void solo_course_choices(const Installation& game, const fs::path& root, const fs::path& defaults,
                         MenuFont& font, MenuSprites& sprites, const MenuStrings& strings) {
    using Action = RaceMenu::Action;
    QSettings prefs("boarderzone-native", "viewer");
    prefs.remove("originalMenu");
    const auto press = [](RaceMenu& menu, const char* id) { return menu.choose(control(menu, id)); };
    const auto launch = [&](RaceMenu& menu, int pages, const char* course, const char* weather, const char* message) {
        for (int i = 1; i < pages; ++i) require(press(menu, "ID_OK") == Action::page, "Cannot advance through solo setup");
        require(press(menu, "ID_OK") == Action::play, "Cannot launch solo event");
        const auto args = menu.arguments();
        require(args.value(args.indexOf("--play-course") + 1) == course &&
                args.value(args.indexOf("--weather") + 1) == weather, message);
    };
    const auto reimport = [&](int level) {
        std::ofstream output(defaults);
        output << "default_environment=\"ID_ENVIRONMENT_SELECTION_ENVIRONMENT_3\";\n"
                  "default_level=\"ID_TRACK_SELECTION_TRACK_" << level << "\";\n"
                  "default_daytime=\"ID_DAYTIME_SELECTION_SUNSET\";\navailable_tracks=3;\n";
        output.close();
        require(bool(output), "Cannot replace imported defaults in the private fixture");
    };

    RaceMenu practice(game, root, font, sprites, strings, "ID_PRACTISE_MENU_SEQUENCE", true);
    require(press(practice, "ID_OK") == Action::page && press(practice, "ID_OK") == Action::page,
            "Cannot reach Practice daylight selection");
    press(practice, "ID_DAYTIME_SELECTION_NIGHT");
    require(press(practice, "ID_BACK") == Action::page && press(practice, "ID_BACK") == Action::page &&
            press(practice, "ID_BACK") == Action::back, "Cannot cancel Practice setup");

    reimport(1);
    RaceMenu air(game, root, font, sprites, strings, "ID_ARCADE_STADIUM_RAMP_SEQUENCE", true);
    launch(air, 3, "data/levels/village/ramp/resource_config.txt", "night",
           "Backing out of Practice lost the lighting or pinned the old venue");

    reimport(2);
    RaceMenu race(game, root, font, sprites, strings, "ID_ARCADE_RACE_SEQUENCE", true);
    require(race.loading().course == "data/levels/village/tracks/medium/resource_config.txt",
            "Launching Big Air pinned the downhill difficulty instead of using the imported level");
    press(race, "ID_TRACK_SELECTION_TRACK_1");
    press(race, "ID_DAYTIME_SELECTION_CLOUDY");
    require(press(race, "ID_BACK") == Action::back, "Cannot cancel Arcade track selection");

    RaceMenu pipe(game, root, font, sprites, strings, "ID_ARCADE_HALF_PIPE_SEQUENCE", true);
    require(pipe.loading().course == "data/levels/village/halfpipe/resource_config.txt",
            "Halfpipe did not use the shared venue");
    press(pipe, "ID_ENVIRONMENT_SELECTION_ENVIRONMENT_2");
    require(press(pipe, "ID_BACK") == Action::back, "Cannot cancel Halfpipe setup");

    RaceMenu attack(game, root, font, sprites, strings, "ID_ARCADE_TIME_ATTACK_SEQUENCE", true);
    launch(attack, 4, "data/levels/forest/tracks/easy/resource_config.txt", "cloudy",
           "Time Attack did not carry over Arcade's track and lighting and Halfpipe's venue");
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
        output << "default_environment=\"ID_ENVIRONMENT_SELECTION_ENVIRONMENT_2\";\n"
                  "default_level=\"ID_TRACK_SELECTION_TRACK_2\";\n"
                  "default_daytime=\"ID_DAYTIME_SELECTION_CLOUDY\";\n"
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

    solo_course_choices(Installation(fixture), fixture, defaults, font, sprites, strings);
}

void cancelled_setup(const Installation& game, const fs::path& root, MenuFont& font, MenuSprites& sprites,
                     const MenuStrings& strings) {
    using Action = RaceMenu::Action;
    constexpr auto attack = "ID_ARCADE_TIME_ATTACK_SEQUENCE";
    QSettings prefs("boarderzone-native", "viewer");
    prefs.remove("originalMenu");
    const auto defaults = read_course_defaults(game);
    const bool village = defaults.environment != "village";
    const bool night = defaults.weather != "night";
    const QString weather = night ? "night" : "sunset";
    const auto next_item = [](RaceMenu& menu, std::string_view item_type) {
        const auto& controls = menu.page().controls;
        const auto button = std::ranges::find_if(controls, [&](const auto& c) {
            return c.kind == "Prev_Next_Button" && c.item_type == item_type && c.direction;
        });
        require(button != controls.end(), "Missing stock equipment arrow");
        menu.choose(int(button - controls.begin()));
    };
    const auto forward = [](RaceMenu& menu) { return menu.choose(control(menu, "ID_OK")); };
    const auto back = [](RaceMenu& menu) { return menu.choose(control(menu, "ID_BACK")); };

    RaceMenu cancelled(game, root, font, sprites, strings, attack, true);
    cancelled.choose(control(cancelled, village ? "ID_ENVIRONMENT_SELECTION_ENVIRONMENT_3" :
                                                  "ID_ENVIRONMENT_SELECTION_ENVIRONMENT_2"));
    cancelled.choose(control(cancelled, night ? "ID_DAYTIME_SELECTION_NIGHT" : "ID_DAYTIME_SELECTION_SUNSET"));
    const auto course = cancelled.loading().course;
    require(forward(cancelled) == Action::page, "Cannot reach Time Attack rider selection");
    next_item(cancelled, "Character");
    require(forward(cancelled) == Action::page, "Cannot reach Time Attack equipment selection");
    next_item(cancelled, "Board");
    cancelled.choose(control(cancelled, defaults.goofy ? "ID_STANCE_SELECTION_REGULAR" : "ID_STANCE_SELECTION_GOOFY"));
    const auto rider = cancelled.new_player();
    require(forward(cancelled) == Action::page, "Cannot reach Time Attack guide settings");
    const auto location = [&](int index) {
        const auto& position = cancelled.page().controls[index].position;
        return QPointF(position.x, position.y);
    };
    const auto date = control(cancelled, "TEXT_ID_GHOST_4_DATE");
    require(cancelled.hit(location(date) + QPointF(10, 12)) == -1,
            "Clicking a ghost date must not select a ghost");
    for (const auto id : {"ID_GUIDE_RIDER_ENABLED_CHECK_BOX", "ID_GHOST_PLAYER_4_ENABLED_CHECK_BOX"}) {
        const auto index = control(cancelled, id);
        const auto anchor = location(index);
        // Both retail Checkbox meshes are 351.4 units wide.
        const auto right = cancelled.hit(anchor + QPointF(345, 20));
        require(cancelled.hit(anchor + QPointF(10, 20)) == index && right == index,
                "Both ends of the stock checkbox must be clickable");
        cancelled.choose(right);
    }
    for (int i = 0; i < 3; ++i) require(back(cancelled) == Action::page, "Back skipped a Time Attack setup page");
    require(back(cancelled) == Action::back, "Back did not leave Time Attack setup without a race");

    RaceMenu reopened(game, root, font, sprites, strings, attack, true);
    for (int i = 0; i < 3; ++i) require(forward(reopened) == Action::page, "Cannot reopen Time Attack setup");
    require(forward(reopened) == Action::play, "Cannot launch Time Attack after backing out");
    const auto args = reopened.arguments();
    const auto argument = [&](const char* option, int offset = 1) { return args.value(args.indexOf(option) + offset); };
    require(reopened.loading().course == course && argument("--play-course") == QString::fromStdString(course) &&
            argument("--weather") == weather, "Backing out lost the selected race course or weather");
    require(argument("--rider") == QString::fromStdString(rider.character) &&
            argument("--rider", 2) == QString::fromStdString(rider.board) && args.contains("--goofy") != defaults.goofy,
            "Backing out lost the selected rider, board or stance");
    require(args.contains("--menu-guide") != defaults.guide &&
            argument("--menu-ghosts") == QString::number(defaults.ghosts ^ 16u) &&
            prefs.value("originalMenu/ghosts").toUInt() == (defaults.ghosts ^ 16u),
            "Backing out lost the selected guide or ghost settings");
}

void arcade_name_entry(const Installation& game, const fs::path& root, MenuFont& font, MenuSprites& sprites,
                       const MenuStrings& strings) {
    using Action = RaceMenu::Action;
    using KeyAction = RaceMenu::KeyAction;
    constexpr auto race = "ID_ARCADE_RACE_SEQUENCE";
    QSettings prefs("boarderzone-native", "viewer");
    prefs.setValue("originalMenu/name", "1/23456789X");
    const auto name = [&] { return prefs.value("originalMenu/name").toString(); };
    std::optional<std::string> editor;
    const auto rider_page = [](RaceMenu& menu) {
        require(menu.choose(control(menu, "ID_OK")) == Action::page, "Cannot reach the Arcade rider page");
        return control(menu, "ID_ARCADE_PLAYER_NAME");
    };
    const auto leave_setup = [](RaceMenu& menu) {
        require(menu.choose(control(menu, "ID_BACK")) == Action::page &&
                menu.choose(control(menu, "ID_BACK")) == Action::back, "Cannot leave Arcade setup without racing");
    };
    const auto send = [](RaceMenu& menu, int focus, int key, const QString& text = {}) {
        QKeyEvent event(QEvent::KeyPress, key, Qt::NoModifier, text);
        return menu.edit(event, focus);
    };

    RaceMenu menu(game, root, font, sprites, strings, race, true, {}, &editor);
    const auto field = rider_page(menu);
    require(send(menu, field, Qt::Key_Z, "z") == KeyAction::typed && name() == "123456789",
            "The full Arcade field did not publish its bounded, masked buffer on a rejected append");
    require(send(menu, field, Qt::Key_Backspace) == KeyAction::typed && name() == "12345678" &&
            send(menu, field, Qt::Key_Slash, "/") == KeyAction::typed && name() == "12345678" &&
            send(menu, field, Qt::Key_Comma, ",") == KeyAction::typed && name() == "12345678,",
            "Backspace, rejected punctuation and accepted comma did not match the Arcade field mask");
    require(send(menu, field, Qt::Key_Return) == KeyAction::typed &&
            send(menu, field, Qt::Key_Backspace) == KeyAction::typed &&
            send(menu, field, Qt::Key_unknown, QStringLiteral("ä")) == KeyAction::typed &&
            send(menu, field, Qt::Key_Escape) == KeyAction::typed && name() == QStringLiteral("12345678ä"),
            "Enter or Escape stopped editing, or a Latin-1 letter exceeded the nine-column limit");
    const auto up = menu.navigate(field, 0, -1);
    require(up != field && send(menu, field, Qt::Key_Up) == KeyAction::typed_and_pass &&
            send(menu, up, Qt::Key_Escape) == KeyAction::pass, "Cannot navigate out of the Arcade name field");
    leave_setup(menu);

    RaceMenu reopened(game, root, font, sprites, strings, race, true, {}, &editor);
    require(name() == QStringLiteral("12345678ä"), "Cancelling the race rolled back the live Arcade name");
    const auto reopened_field = rider_page(reopened);
    for (int i = 0; i < 9; ++i) send(reopened, reopened_field, Qt::Key_Backspace);
    require(send(reopened, reopened_field, Qt::Key_Backspace) == KeyAction::typed && name() == "Your Name",
            "Empty Backspace lost its typing cue or the cleared editor lost the race-name fallback");
    leave_setup(reopened);

    RaceMenu cleared(game, root, font, sprites, strings, race, true, {}, &editor);
    require(send(cleared, rider_page(cleared), Qt::Key_N, "N") == KeyAction::typed && name() == "N",
            "Reopening the cleared field replaced its buffer with the saved race-name fallback");
}

void arcade_forest_routes(const Installation& game, const fs::path& progress, MenuFont& font, MenuSprites& sprites,
                          const MenuStrings& strings) {
    using Action = RaceMenu::Action;
    // Unlock both difficulties in a private progress namespace without changing the stock race data.
    require(save_promotion(progress, 3), "Cannot unlock the Forest tracks for the Arcade test");
    QSettings prefs("boarderzone-native", "viewer");
    for (const bool hard : {false, true}) {
        prefs.setValue("originalMenu/character", "Akiko");
        RaceMenu menu(game, progress, font, sprites, strings, "ID_ARCADE_RACE_SEQUENCE", true);
        const auto press = [&](const char* id) { return menu.choose(control(menu, id)); };
        press("ID_ENVIRONMENT_SELECTION_ENVIRONMENT_2");
        press(hard ? "ID_TRACK_SELECTION_TRACK_3" : "ID_TRACK_SELECTION_TRACK_2");
        require(press("ID_OK") == Action::page, "Cannot reach the Arcade rider page");
        press("Character_Next");
        press("Character_Next");
        require(press("ID_OK") == Action::page && press("ID_OK") == Action::play,
                "Cannot start the selected Forest Arcade race");

        const auto args = menu.arguments();
        require(args.contains("--arcade"), "Forest menu did not launch Arcade Race");
        const auto arg = [&](const char* option, int offset = 1) {
            return args.value(args.indexOf(option) + offset).toStdString();
        };
        const auto course = arg("--play-course");
        const auto weather = arg("--weather");
        const auto race = arcade_race(game, course, arg("--rider"), arg("--rider", 2), 1, arg("--name"));
        LiveRide human(game, race.course, career_character(race.human), career_board(race.human), weather,
                       false, RaceDistance::Full, args.contains("--goofy"));
        const RaceField field(game, race, human);
        const auto report = field.report();
        const auto& riders = report.at("riders");
        require(riders.at(field.human_lane()).at("character") == "Vincent", "Forest Arcade did not start as Vincent");
        const auto expect_route = [&](const char* name, int route, int bucket) {
            const auto rival = std::ranges::find_if(riders, [&](const auto& row) { return row.at("character") == name; });
            if (rival == riders.end() || rival->value("route", -1) != route || rival->value("bucket", -1.f) != bucket)
                throw std::runtime_error("Wrong Arcade route or speed bucket for " + std::string(name) + " on " + course);
        };
        // Both originals skip Vincent's rating slot; Mike wraps to player_0, not Hard's extra player_5.
        // The selected buckets and their single routes are the same for all fourteen rating offsets.
        expect_route("Ulrika", hard ? 6 : 9, hard ? 63 : 78);
        if (hard) expect_route("Mike", 3, 0);
    }
}

void art_cases(const fs::path& root, const fs::path& work, const fs::path& captures, const fs::path& archive) {
    require(qputenv("XDG_DATA_HOME", fs::absolute(work).c_str()), "Cannot isolate artwork");
    require(fs::create_directories(captures), "Choose a new directory for menu captures");
    const auto save = [&](const QImage& image, const char* name) {
        QFile file(QFile::decodeName((captures / name).c_str()));
        require(file.open(QIODevice::WriteOnly | QIODevice::NewOnly) && image.save(&file, "PNG"), "Cannot save menu art");
    };
    const auto frame = [](auto draw) {
        QImage picture(2048, 1536, QImage::Format_ARGB32);
        picture.fill(Qt::black);
        {
            QPainter painter(&picture);
            set_menu_canvas(painter, picture.size());
            draw(painter);
        }
        return picture;
    };
    const Installation game(root);
    const auto strings = menu_captions(game);
    MenuFont font(game, {});
    const auto launch = race_loading(strings, "data/levels/practice/tracks/easy/resource_config.txt", "TEXT_ID_PRACTISE");
    const auto loading = [&](const Installation& source, const ArtPack& art) {
        const MenuLoadingScreen screen(source, font, launch, art);
        return frame([&](QPainter& painter) { screen.draw(painter, font, menu_canvas); });
    };
    QSettings prefs("boarderzone-native", "viewer");
    prefs.setValue("quality", "Enhanced");
    const auto original = loading(game, menu_art_pack({}, false));
    save(original, "loading-stock.png");
    install_art_pack(archive);
    prefs.setValue("quality", "Classic");
    require(loading(game, menu_art_pack({}, false)) == original, "Installed art displaced the Classic loading screen");
    prefs.setValue("quality", "Enhanced");
    require(loading(game, menu_art_pack({}, true)) == original, "Safe mode replaced loading artwork");
    const auto pack = menu_art_pack({}, false);
    const auto enhanced = loading(game, pack);
    require(enhanced != original, "Enhanced loading screen did not use installed artwork");
    save(enhanced, "loading-enhanced.png");

    // Each edition has the same source filenames but a different tiled picture.
    // Check the centers, away from the resampled gutters and the caption bands.
    const bool us = game_edition(game) == "Boarder Zone";
    const auto page = loading_backdrop(game, pack);
    require(page.size() == QSize(4096, 3072), "Loading artwork was flattened to the legacy canvas");
    for (int slot = 0; slot < 12; ++slot) {
        const auto key = std::string(us ? "data/general/loading/us/load" : "data/general/loading/load") +
                         std::to_string(slot) + ".tga";
        const auto bytes = pack.find(key);
        const auto source = QImage::fromData(bytes.data(), int(bytes.size()));
        require(source.size() == QSize(1024, 1024), "Missing enhanced loading tile");
        const auto a = source.pixel(512, 512);
        const auto b = page.pixel(slot % 4 * 1024 + 512, slot / 4 * 1024 + 512);
        require(std::max({std::abs(qRed(a) - qRed(b)), std::abs(qGreen(a) - qGreen(b)),
                          std::abs(qBlue(a) - qBlue(b))}) <= 5, "Wrong loading tile, edition or crop");
    }

    const auto overlay = work / "overlay";
    tile(overlay / "data/general/loading/load0.tga", 143);
    const Installation modded(root, {overlay});
    const auto mod_art = menu_art_pack({overlay}, false);
    const auto custom = loading(modded, mod_art);
    require(custom.pixel(256, 256) == qRgb(143, 0, 0) && custom == loading(modded, {}),
            "Installed artwork overrode a modded loading screen");
    // Compare the adjacent tile before the 2x canvas filter blends its first
    // column with the changed edge of the modded tile.
    const QRect adjacent(256, 0, 256, 256);
    require(loading_backdrop(modded, mod_art).copy(adjacent) == loading_backdrop(game, {}).copy(adjacent),
            "A modded tile displaced the adjacent stock tile");

    const auto devices = menu_selection_page(game, strings, "ID_OPTIONS_CONTROLS");
    for (const auto& device : devices.controls) {
        if (device.id != "ID_CONTROL_DEVICE_SELECTION_KEYBOARD" && device.id != "ID_CONTROL_DEVICE_SELECTION_JOYSTICK")
            continue;
        for (const auto* name : {&device.mesh, &device.selected_mesh}) {
            MenuSprites stock, updated;
            load_menu_sprites(stock, game, *name);
            load_menu_sprites(updated, game, *name, {}, {}, pack);
            const QPointF anchor(device.position.x, device.position.y);
            for (const auto& key : {*name, *name + "_focus"}) {
                const auto& a = stock.at(key);
                const auto& b = updated.at(key);
                require(a.bounds(anchor) == b.bounds(anchor) && b.image.width() > a.image.width(),
                        "Controls lost high-resolution art or changed hit areas");
            }
        }
    }

    const auto templates = read_settings(game.require("data/main_menu/templates/page_list.txt"));
    QWidget viewer;
    MenuFilms films;
    const auto draw = [&](const RaceMenu& menu, const ArtPack& art) {
        const auto& name = menu.page().background_template;
        MenuBackdrop background(game, name, films, &viewer, block(templates, name), art);
        background.play(false);
        return frame([&](QPainter& painter) {
            background.draw(painter, background.transition().pose());
            menu.draw(painter, menu.initial_focus(), 0, true);
        });
    };
    for (const auto* event : {"ID_HALL_OF_FAME_SEQUENCE", "ID_PRACTISE_MENU_SEQUENCE"}) {
        MenuSprites classic_sprites, enhanced_sprites;
        RaceMenu classic(game, root, font, classic_sprites, strings, event, false);
        RaceMenu updated(game, root, font, enhanced_sprites, strings, event, false, {}, nullptr, pack);
        const auto check = [&](const char* before, const char* after) {
            for (int i = 0; i < int(classic.page().controls.size()); ++i) {
                const auto box = classic.focus_bounds(i);
                require(updated.focus_bounds(i) == box && updated.hit(box.center()) == classic.hit(box.center()),
                        "Enhanced menu art changed a control's size or click target");
            }
            // Compare the actual controls and previews independently of the
            // background; a changed backdrop alone must not pass this check.
            const auto foreground = [&](const RaceMenu& menu) {
                return frame([&](QPainter& painter) { menu.draw(painter, menu.initial_focus(), 0, true); });
            };
            require(foreground(classic) != foreground(updated), "Menu preview still used the stock artwork");
            save(draw(classic, {}), before);
            save(draw(updated, pack), after);
        };
        if (std::string_view(event) == "ID_HALL_OF_FAME_SEQUENCE") {
            check("courses-stock.png", "courses-enhanced.png");
        } else {
            check("rider-stock.png", "rider-enhanced.png");
            for (auto* menu : {&classic, &updated})
                require(menu->choose(control(*menu, "ID_OK")) == RaceMenu::Action::page, "Cannot open board selector");
            check("board-stock.png", "board-enhanced.png");
        }
    }
    set_art_pack_enabled(false);
    require(loading(game, menu_art_pack({}, false)) == original, "Disabling the pack did not restore the loading screen");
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
            QKeyEvent erase(QEvent::KeyPress, Qt::Key_Backspace, Qt::NoModifier);
            require(menu.edit(erase, int(field - controls.begin())) == RaceMenu::KeyAction::typed,
                    "The focused Arcade name could not be cleared");
        }
        const auto args = menu.arguments();
        const auto expected = clear ? "Your Name" : "A";
        require(args.value(args.indexOf("--name") + 1) == expected &&
                prefs.value("originalMenu/name").toString() == expected, "Arcade name lost on save or launch");
    }
    arcade_name_entry(game, root, font, sprites, strings);
    RaceMenu practice(game, root, font, sprites, strings, "ID_PRACTISE_MENU_SEQUENCE", false);
    const auto launch = practice.loading();
    require(launch.location == strings.at("TEXT_ID_LOADING") + " " + strings.at("TEXT_ID_Practice_Tracks_Easy") &&
            launch.event == strings.at("TEXT_ID_GET_READY_FOR") + " " + strings.at("TEXT_ID_PRACTISE"),
            "Practice selection used a different course or event for the loading picture");
    const auto render = [&](const MenuLoadingScreen& screen, QSize size) {
        QImage image(size, QImage::Format_ARGB32);
        {
            QPainter painter(&image);
            const auto visible = set_menu_canvas(painter, size);
            screen.draw(painter, font, visible);
        }
        return image;
    };
    const QSize classic_size(1024, 768);
    const MenuLoadingScreen screen(game, font, launch);
    const MenuLoadingScreen no_text(game, font, {launch.course, {}, {}});
    const auto picture = render(screen, classic_size);
    const auto blank = render(no_text, classic_size);
    const auto wide = render(screen, {1536, 768});
    const auto wide_blank = render(no_text, {1536, 768});
    require(wide.copy(256, 0, 1024, 768) == picture, "Wide loading screen rescaled the original canvas or its captions");
    require(wide.copy(0, 0, 256, 768) == wide_blank.copy(0, 0, 256, 768) &&
            wide.copy(1280, 0, 256, 768) == wide_blank.copy(1280, 0, 256, 768),
            "Loading captions leaked into the extended background");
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
    const MenuLoadingScreen custom_course(modded, font, {"data/levels/forest/ramp/resource_config.txt", {}, {}});
    const auto custom = render(custom_course, classic_size);
    const auto custom_wide = render(custom_course, {1536, 768});
    require(custom_wide.pixel(128, 128) == custom.pixel(128, 128) &&
            custom_wide.pixel(1408, 128) == custom.pixel(896, 128),
            "Loading tile artwork was not extended into both sides");
    for (int slot = 0; slot < 12; ++slot) {
        const auto sample = custom.pixel(128 + (slot % 4) * 256, 128 + (slot / 4) * 256);
        const auto red = unsigned(slot == 6 ? 240 : 10 + slot);
        require(sample == (0xff000000u | (red << 16)), "Local override changed a neighboring loading tile or row");
    }
    arcade_forest_routes(game, work, font, sprites, strings);
    if (root != fixture) import_game(root, fixture, {});
    cancelled_setup(game, root, font, sprites, strings);
    race_choices(fixture, work / "race-options", font, sprites, strings);
}
} // namespace

int main(int argc, char** argv) try {
    QApplication app(argc, argv);
    QTemporaryDir temporary;
    if (!temporary.isValid() || argc < 2 || argc > 4) return 1;
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, temporary.path());
    QSettings::setPath(QSettings::NativeFormat, QSettings::SystemScope, temporary.path());
    const fs::path work(temporary.path().toStdString());
    const auto fixture = work / "Game";
    auto root = fs::canonical(argv[1]);
    if (!fs::is_directory(root)) {
        import_game(root, fixture, {});
        root = fixture;
    }
    if (argc == 4) {
        art_cases(root, work, argv[2], argv[3]);
        return 0;
    }
    captions();
    rider_names(work);
    installed(root, fixture, work, argc == 3 ? argv[2] : nullptr);
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
