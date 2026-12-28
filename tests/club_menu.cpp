#include "club_menu.hpp"
#include "club_session.hpp"
#include "menu_model.hpp"
#include "menu_results.hpp"
#include "profile_menu.hpp"
#include "race_menu.hpp"
#include <QAbstractButton>
#include <QApplication>
#include <QKeyEvent>
#include <QMessageBox>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>
#include <algorithm>
#include <array>
#include <fstream>
#include <iostream>
#include <iterator>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace {
using namespace boarder;
using Action = ClubMenu::Action;

void require(bool ok, const char* message) {
    if (!ok) throw std::logic_error(message);
}
void reject(auto action) {
    try { action(); } catch (const std::runtime_error&) { return; }
    throw std::logic_error("Accepted a stale or locked event");
}

int control(const auto& menu, std::string_view id) {
    const auto& controls = menu.page().controls;
    const auto it = std::ranges::find(controls, id, &MenuSelectionControl::id);
    if (it == controls.end()) throw std::logic_error("Missing control: " + std::string(id));
    return int(it - controls.begin());
}
int target(const auto& menu, std::string_view id) {
    const auto index = control(menu, id);
    const auto bounds = menu.focus_bounds(index);
    if (bounds.isEmpty() || menu.hit(bounds.center()) != index)
        throw std::logic_error("Cannot select: " + std::string(id));
    return index;
}

void check_captions(const Installation& game, MenuFont& font, const MenuStrings& captions) {
    const auto raw = menu_strings(game);
    const auto main = menu_page(game, captions, "ID_MAIN_MENU");
    const auto defaults = read_settings(game.require("data/fonts/frnk/frnk.dat"));
    const auto cell_width = number(defaults, "default_width");
    const auto paint = [&](std::string_view label) {
        font.include(label);
        QImage image(820, 80, QImage::Format_RGBA8888);
        image.fill(Qt::transparent);
        {
            QPainter painter(&image);
            font.draw(painter, {}, label, 1.5f, image.width());
        }
        return image;
    };
    // On both discs the fallback artwork is also the installed exclamation
    // glyph. A phrase already ending in it still displays a second one.
    const auto& mark = raw.at("TEXT_ID_EXCLAMATION");
    const auto check = [&](const std::string& caption, const std::string& id) {
        const auto& plain = raw.at(id);
        const auto rendered = paint(caption);
        require(rendered != paint(plain) && rendered == paint(plain + mark), "Wrong localized end glyph");
        require(font.width(caption) == font.width(plain) + cell_width, "Wrong end glyph advance");
    };
    check(main.title, "ID_LABEL_MAINMENU_HEADLINE");
    check(main.buttons.front().label, main.buttons.front().action);
    check(captions.at("TEXT_ID_WHICH_IS_A_RECORD"), "TEXT_ID_WHICH_IS_A_RECORD");
    require(main.subtitle.empty() && captions.at("ID_DUMMY").empty(), "Blank label acquired an end glyph");
}

void check_character_description_layout(const Installation& game, MenuFont& font) {
    MenuSelectionControl control;
    control.position = {12, 14};
    control.scale = .5f;
    control.left_edge = {.25f, 0, 0};
    control.right_edge = {-.25f, 0, 0};
    const auto defaults = read_settings(game.require("data/fonts/frnk/frnk.dat"));
    const float glyph_cell = number(defaults, "default_height");
    // The installed I and W entries specify only width. Their outer bottom
    // is the DAT outer extent, not the full height of the textured plane.
    const float advance = (2 * glyph_cell - number(defaults, "default_base_y")) * control.scale;
    const float width = font.width("I") * control.scale;
    const float fallback_width = font.width("\xff") * control.scale;
    const float gap = font.width(" ") * control.scale;
    const QPointF first(control.position.x, control.position.y);
    const QPointF step(advance * control.left_edge.x, advance);
    const float fallback_advance = glyph_cell * control.scale;
    const QPointF fallback_step(fallback_advance * control.left_edge.x, fallback_advance);
    font.include("IW\xff");
    const auto paint = [](auto draw) {
        QImage image(192, 100, QImage::Format_ARGB32);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        draw(painter);
        painter.end();
        return image;
    };
    const auto actual = [&](std::string_view text) {
        return paint([&](QPainter& painter) { font.draw_text_shower(painter, text, control); });
    };
    const auto word = [&](QPainter& painter, QPointF at, std::string_view text) {
        font.draw(painter, at, text, control.scale, 192);
    };

    control.width = 2 * width + fallback_width + 2 * gap + 4;
    const auto justified = paint([&](QPainter& painter) {
        word(painter, first, "I");
        word(painter, first + QPointF(width + gap + 2, 0), "I");
        word(painter, first + QPointF(control.width - fallback_width, 0), "\xff");
        word(painter, first + fallback_step, "I");
        word(painter, first + fallback_step + QPointF(control.width - advance * .5f - width, 0), "I");
        word(painter, first + fallback_step + step, "\xff");
    });
    require(actual("I  I\t\xff I I \xff") == justified, "Character lines lost justification, edge taper or metric row advance");

    control.right_edge = control.left_edge;
    control.width = 2 * width + gap + 4;
    const auto oversized = paint([&](QPainter& painter) {
        word(painter, first, "WWWW");
        word(painter, first + step, "I");
        word(painter, first + step + QPointF(width + gap, 0), "I");
    });
    require(actual("WWWW I I") == oversized, "Character description shrank an oversized word or stretched its final line");
}

void check_track_hits(const Installation& game, const Installation& mixed, const fs::path& root,
                      const MenuStrings& strings) {
    constexpr auto hall = "ID_HALL_OF_FAME_SEQUENCE";
    constexpr auto medium_id = "ID_HALL_OF_FAME_TRACK_SELECTION_TRACK_1";
    constexpr auto hard_id = "ID_HALL_OF_FAME_TRACK_SELECTION_TRACK_2";
    const auto position = [](const RaceMenu& menu, int index) {
        const auto& p = menu.page().controls[index].position;
        return QPointF(p.x, p.y);
    };
    MenuFont font(game, {});
    MenuSprites sprites;
    RaceMenu stock(game, root, font, sprites, strings, hall, true);
    const int hard = control(stock, hard_id), medium = control(stock, medium_id);
    const auto origin = position(stock, hard);
    const auto edge = stock.focus_bounds(hard).topRight();
    require(stock.hit(edge) == hard && stock.hit(edge + QPointF(.125, 0)) == -1,
            "The track button must include its exact mesh boundary, not its rounded image width");
    const auto overlap = origin + QPointF(5, 72);
    require(stock.focus_bounds(medium).contains(overlap) && stock.hit(overlap) == hard,
            "Overlapping track controls no longer prefer the last drawn control");
    const int forest = control(stock, "ID_ENVIRONMENT_SELECTION_ENVIRONMENT_2");
    const int air = control(stock, "ID_HALL_OF_FAME_TRACK_SELECTION_TRACK_4");
    require(stock.navigate(hard, 0, -1) == forest && stock.navigate(hard, 0, 1) == air,
            "The stock Hall of Fame track's vertical neighbors changed");

    // The stock regular plate and small button have different extents.
    RaceMenu separate(mixed, root, font, sprites, strings, hall, true);
    const auto outline = separate.focus_bounds(hard);
    const auto gap = origin + QPointF(240, 2);
    const QPointF plate_edge(outline.right(), origin.y() + 100);
    require(separate.hit(origin + QPointF(190, 2)) == hard &&
            separate.hit(origin + QPointF(240, 100)) == hard,
            "The ordinary button and its attached plate must each accept a click");
    require(outline.contains(gap) && separate.hit(gap) == -1,
            "The empty corner between the track plate and button was clickable");
    require(separate.hit(plate_edge) == hard && separate.hit(plate_edge + QPointF(.125, 0)) == -1,
            "The track plate must include its exact mesh boundary, not its rounded image width");
    const auto selected_only = origin + QPointF(280, 100);
    require(separate.hit(selected_only) == -1 && separate.choose(hard) == RaceMenu::Action::update &&
            separate.hit(selected_only) == -1,
            "Painting a different selected mesh must not replace the track button's hit bound");
    require(separate.navigate(hard, 0, -1) == forest && separate.navigate(hard, 0, 1) == air,
            "The pointer-only plate changed which controls the arrow keys reach");

    // The unmodified game leaves Medium open and Hard locked. A supplied
    // installation may have a Windows save whose availability differs.
    const auto availability = read_unlocks(game);
    if (track_available(availability, "medium") && !track_available(availability, "hard")) {
        RaceMenu locked(game, root, font, sprites, strings, "ID_ARCADE_RACE_SEQUENCE", true);
        const int open = control(locked, "ID_TRACK_SELECTION_TRACK_2");
        const int hard_locked = control(locked, "ID_TRACK_SELECTION_TRACK_3");
        const auto course = locked.loading().course;
        require(locked.hit(position(locked, hard_locked) + QPointF(140, 100)) == -1 &&
                locked.hit(position(locked, hard_locked) + QPointF(12, 48)) == open,
                "A locked track accepted clicks or intercepted an enabled track underneath");
        require(locked.navigate(open, 1, 0) == control(locked, "ID_BACK") &&
                locked.choose(hard_locked) == RaceMenu::Action::update && locked.loading().course == course,
                "A locked track received keyboard focus or replaced the current course");
    }
}

void check_track_captions(const Installation& game, const fs::path& root, const fs::path& overlay,
                          const MenuStrings& strings) {
    constexpr auto id = "ID_HALL_OF_FAME_TRACK_SELECTION_TRACK_2";
    constexpr auto page = "supreme/main_menu/main_menu/id_hall_of_fame_choose_track.txt";
    constexpr auto offsets = "supreme/main_menu/main_menu/menu_text_offsets.txt";
    constexpr auto font_data = "data/fonts/frnk/frnk.dat";
    const auto replace = [&](const fs::path& folder, const char* file, std::string_view field,
                             std::string_view value, std::string_view replacement) {
        const auto path = folder / file;
        std::ifstream input(fs::exists(path) ? path : game.require(file), std::ios::binary);
        std::string contents(std::istreambuf_iterator<char>{input}, {});
        const auto start = contents.find(field);
        const auto position = contents.find(value, start);
        require(position != std::string::npos, "Missing track fixture field");
        contents.replace(position, value.size(), replacement);
        fs::create_directories(path.parent_path());
        std::ofstream output(path, std::ios::binary);
        output << contents;
        output.close();
        require(bool(output), "Cannot write track caption fixture");
    };
    const auto check = [&](const Installation& assets, QPointF offset, bool focused, const char* message) {
        MenuFont font(assets, {});
        MenuSprites sprites;
        auto labels = strings;
        const auto paint = [&](std::string text) {
            labels.at(id) = std::move(text);
            RaceMenu menu(assets, root, font, sprites, labels, "ID_HALL_OF_FAME_SEQUENCE", true);
            const auto index = control(menu, id);
            menu.choose(focused ? index : control(menu, "ID_HALL_OF_FAME_TRACK_SELECTION_TRACK_0"));
            QImage image(1024, 768, QImage::Format_ARGB32);
            image.fill(Qt::transparent);
            {
                QPainter painter(&image);
                menu.draw(painter, focused ? index : -1, 0, true);
            }
            const auto& p = menu.page().controls[index].position;
            require(menu.hit(QPointF(p.x + 70, p.y - 5)) == -1,
                    "The focus bevel must not expand the track button's hit bound");
            return image;
        };
        const auto blank = paint({});
        const std::string label("A\0", 2);
        const auto actual = paint(label);
        const auto layout = menu_selection_page(assets, labels, "ID_HALL_OF_FAME_CHOOSE_TRACK");
        const auto track = std::ranges::find(layout.controls, id, &MenuSelectionControl::id);
        require(track != layout.controls.end(), "Missing Hall of Fame track layout");
        const auto region = sprites.at(track->mesh).bounds({track->position.x, track->position.y});
        const auto font_settings = read_settings(assets.require(font_data));
        const auto height = number(font_settings, "default_height");
        auto expected = blank;
        {
            QPainter painter(&expected);
            font.draw(painter, QPointF(region.left(), region.center().y() - height * .5) + offset,
                      label, 1, font.width(label));
        }
        require(expected != blank && actual == expected, message);
    };

    check(game, {35, 95}, false, "Small track caption is not centered against the ordinary button");
    const auto regular = overlay / "RegularPlate";
    replace(regular, page, id, "\"Track_Plate_Small\"", "\"Track_Plate\"");
    replace(regular, page, id, "\"Track_Button_Small_Selected\"", "\"Track_Button_Selected\"");
    const Installation mixed(root, {regular});
    check(mixed, {50, 143}, false, "Track caption offset followed its group instead of its plate");
    check_track_hits(game, mixed, root, strings);

    const auto moved = overlay / "MovedCaption";
    replace(moved, offsets, "small_track_radio_button_label_offset", "{35,95,0}", "{35,72,0}");
    check(Installation(root, {moved}), {35, 72}, true, "Track caption ignored authored Y or used focused artwork bounds");

    const auto shorter = overlay / "ShorterText";
    const auto defaults = read_settings(game.require(font_data));
    const auto* height = find_setting(defaults, "default_height");
    require(height != nullptr, "Missing installed font height");
    replace(shorter, font_data, "default_height", height->value, "32");
    check(Installation(root, {shorter}), {35, 95}, false, "Track caption ignored a change in the height of its text");
}

void check_rider_preview(const Installation& game, const MenuStrings& strings) {
    const auto page = menu_selection_page(game, strings, "ID_CHOOSE_CHARACTER");
    const auto preview = std::ranges::find(page.controls, std::string_view("Character_Shower"), &MenuSelectionControl::kind);
    require(preview != page.controls.end(), "Missing character preview");
    constexpr auto rider = "data/characters/akiko/plrcnf.txt";
    const auto paint = [](MenuModel& model, double seconds, bool frozen = false) {
        QImage image(1024, 768, QImage::Format_ARGB32);
        image.fill(Qt::transparent);
        {
            QPainter painter(&image);
            model.draw(painter, seconds, frozen);
        }
        return image;
    };
    const auto same_outline = [](const QImage& a, const QImage& b) {
        for (int y = 0; y < a.height(); ++y) {
            const auto* left = reinterpret_cast<const QRgb*>(a.constScanLine(y));
            const auto* right = reinterpret_cast<const QRgb*>(b.constScanLine(y));
            for (int x = 0; x < a.width(); ++x)
                if ((left[x] >> 24) != (right[x] >> 24)) return false;
        }
        return true;
    };

    MenuModel first(game, *preview, rider);
    const auto initial = paint(first, 12);
    const auto middle = paint(first, 12.125);
    require(paint(first, 12.125) == middle, "Duplicate repaint advanced the rider");
    MenuModel second(game, *preview, rider);
    require(paint(second, 8) == initial, "New selector inherited an earlier rider clock");
    const auto stepped = paint(first, 12.25);
    const auto direct = paint(second, 8.25);
    require(!same_outline(stepped, direct), "Rider Z ignored the preceding display time");
    require(paint(first, 3) == initial && paint(first, 3.25) == direct, "Rider did not restart with the clock");
    const auto still = paint(first, 4, true);
    require(still != initial && paint(first, 5, true) == still && paint(first, 6) == initial,
            "Frozen rider depended on prior animation or leaked its phase");

    // Match clip phase 3/16 exactly: 1.25 s at the zero-Z fallback rate,
    // or 1 s at 0.375 half-turns/s. Only X can move the first interval's
    // silhouette; both other axes must already change its illumination.
    const auto interval = [&](glm::vec3 spin, double seconds) {
        auto control = *preview;
        control.rot_speed = spin;
        MenuModel model(game, control, rider);
        paint(model, 0);
        return paint(model, seconds);
    };
    const auto resting = interval({0, 0, 0}, 1.25);
    const auto around_y = interval({0, .375f, 0}, 1.25);
    const auto around_z = interval({0, 0, .375f}, 1);
    require(same_outline(resting, around_y) && same_outline(resting, around_z),
            "Rider used the new Y or Z angle too soon");
    require(resting != around_y && resting != around_z, "Rider lighting lagged behind the current angles");
    require(!same_outline(resting, interval({.375f, 0, 0}, 1.25)), "Rider X angle lagged a display");
}

void check_selector_lighting(const fs::path& root, const fs::path& overlay) {
    const auto script = overlay / "supreme/main_menu/main_menu/character_selection_lights.txt";
    fs::create_directories(script.parent_path());
    const auto configure = [&](std::string_view ambient, std::string_view lights) {
        std::ofstream file(script);
        file << ambient << '\n' << lights;
        file.close();
        require(bool(file), "Cannot write selector light settings");
    };
    constexpr std::string_view dark = "Ambient { color = {0,0,0}; }";
    configure(dark, {});
    const Installation game(root, {overlay});
    MenuSelectionControl control;
    control.kind = "Character_Shower";
    control.preview_box = {{497, 369, 0}, {527, 399, 0}}; // Page centre gives an exact zero model pivot.
    const auto paint = [&](std::string_view ambient, std::string_view lights = {}) {
        configure(ambient, lights);
        MenuModel model(game, control, "data/characters/akiko/plrcnf.txt");
        QImage image(1024, 768, QImage::Format_ARGB32);
        image.fill(Qt::transparent);
        {
            QPainter painter(&image);
            model.draw(painter, 0, false);
        }
        return image;
    };
    const auto unlit = paint(dark);
    require(unlit == paint(dark, R"(
        Point {}
        Point { location = {0,0,-2}; color = {1,0,0}; }
        Directional_Point {}
    )"), "Plain or coincident point light changed the preview");
    const auto lit = paint(dark, "Directional {}");
    require(lit != unlit && lit == paint(dark, "Directional { direction = {0,0,2}; color = {1,1,1}; }"),
            "Directional light lost its default axis, color or normalization");

    const auto white = paint("Ambient {}");
    require(white == paint("Ambient { color = {1,1,1}; }", "Directional { color = {4,4,4}; }"),
            "Overbright preview color was applied to the texture before saturation");
    require(paint("Ambient { color = {.4981,.4981,.4981}; }") ==
            paint("Ambient { color = {.501,.501,.501}; }"),
            "Two ambient levels in the same truncated byte rendered differently");

    control.offset.z = 2;
    const auto half = paint(dark, "Directional { color = {.5,.5,.5}; }");
    require(half == paint(dark, "Directional_Point { damp = 4; }") &&
            half == paint(dark, "Directional_Point { location = {0,0,1.5}; intensity = .5; }"),
            "Directional point defaults or distance attenuation changed the preview");

    bool zero_rejected = false;
    try {
        paint(dark, "Directional { direction = {0,0,0}; }");
    } catch (const std::runtime_error& error) {
        zero_rejected = std::string_view(error.what()) == "Invalid selector light direction";
    }
    require(zero_rejected, "Zero directional vector was accepted");
}

void check_results_heading(const Installation& game, const fs::path& fixture, MenuFont& font,
                           const MenuSprites& sprites, MenuStrings strings) {
    strings.at("TEXT_ID_NAME") = "W";
    strings.at("TEXT_ID_POS") = "I";
    strings.at("TEXT_ID_AMP") = "A";
    strings.at("TEXT_ID_TECH_MERITS") = "T";
    strings.at("TEXT_ID_TOTAL") = "S";
    const auto control = menu_selection_page(game, strings, "ID_IN_GAME_RESULTS").controls.front();
    const QPointF origin(control.position.x, control.position.y);
    // Only sample the first column of the header, before the next cell can start.
    const auto paint = [&](auto draw) {
        QImage image(28, 36, QImage::Format_ARGB32);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        painter.translate(-origin);
        draw(painter);
        painter.end();
        return image;
    };
    const auto header = [&](const MenuResults& results) {
        return paint([&](QPainter& painter) { results.draw(painter, font, sprites, control, 0, true); });
    };
    const auto glyph = [&](std::string_view text) {
        return paint([&](QPainter& painter) { font.draw(painter, origin, text, 1, 1024); });
    };

    constexpr auto course = "data/levels/village/ramp/resource_config.txt";
    fs::create_directories((fixture / course).parent_path());
    std::ofstream empty_course(fixture / course);
    empty_course.close();
    require(bool(empty_course), "Cannot create a venue with no saved leaderboard");
    const MenuResults event(font, control, EventStandings(strings, Discipline::BigAir, nlohmann::json::array()));
    const MenuResults hall(Installation(fixture), strings, font, control, {}, course);
    const auto name = glyph("W"), place = glyph("I");
    require(name != place && header(event) == name && header(hall) == place,
            "Exhibition results and the Hall of Fame must start with different columns");
}

void check_failed_next_exhibition(const fs::path& root, const fs::path& work, const MenuStrings& strings,
                                  MenuFont& font, MenuSprites& sprites) {
    constexpr auto venue = "data/levels/forest/ramp/resource_config.txt";
    const auto overlay = work / "Overlay";
    const auto broken_tile = overlay / course_content_directory(venue) / "load0.tga";
    fs::create_directories(broken_tile.parent_path());
    std::ofstream broken(broken_tile);
    broken << "not a TGA";
    broken.close();
    require(bool(broken), "Cannot prepare the broken venue loading tile");

    const Installation game(root, {overlay});
    const PlayerProfiles profiles(game, root);
    const auto folder = work / "Player";
    auto player = new_championship(game, root, 26, "Probe", "data/characters/akiko/plrcnf.txt",
                                   "data/boards/board_1/boardcnf.txt");
    player.career.completed = {1, 41, 2, 1};
    player.career.human.standings = {{{7, 1}, {1, 3}, {14, 1}}};
    for (auto& opponent : player.career.opponents) opponent.standings[1] = {16, 1};
    for (std::size_t i = 0; i < 3; ++i) player.career.opponents.at(i).standings[1].club = 3;
    save_championship(folder, player);

    ClubSession session(game, root, profiles, folder, Discipline::BigAir);
    ClubMenu old(game, font, sprites, strings, session.player(), session.discipline());
    const auto order = race_grid(player.career, Discipline::BigAir);
    const auto round = award_race(player.career, order, player.seed, player.standings, Discipline::BigAir);
    require(round.ceremony && round.standing == 4 && ceremony_club(round.previous_club, round.standing) == 3,
            "A four-rider top club should keep the original ceremony wording at the transfer boundary");
    save_championship(folder, player);

    auto [menu, action] = resume_club(game, font, sprites, strings, session, "ID_IN_GAME_NEXT_EXHIBITION");
    require(action == Action::compete, "Next Event did not request another Exhibition");
    const auto loading = session.loading(strings, "event");
    require(loading.course == venue, "Next Event used the old club's venue after relegation");
    reject([&] { race_loading_picture(game, font, loading); });

    const auto saved = profiles.read(folder);
    require(saved.revision == player.revision && saved.seed == player.seed &&
            saved.career.completed == std::array<std::uint32_t, 4>{1, 41, 0, 1} &&
            saved.career.human.standings == std::array{ClubStanding{7, 1}, ClubStanding{0, 2}, ClubStanding{14, 1}},
            "Failed next event lost the completed round or altered another series");
    require(old.page().title_id == "ID_LABEL_ONE_EVENT_EXHIBITION_3_HEADLINE" &&
            menu->page().title_id == "ID_LABEL_ONE_EVENT_EXHIBITION_2_HEADLINE" &&
            menu->initial_focus() == target(*menu, "ID_OEE_RACE_SEQUENCE"),
            "Failed next event left the old competition page or lost focus on the new club");
}

void check_club(const Installation& game, MenuFont& font, MenuSprites& sprites, const MenuStrings& strings,
                const Championship& player, Discipline discipline) {
    const bool downhill = discipline == Discipline::Downhill;
    const std::string prefix = downhill ? "ID_CHAMPIONSHIP_" : "ID_OEE_";
    ClubMenu menu(game, font, sprites, strings, player, discipline);
    auto choose = [&](std::string_view id) { return menu.choose(target(menu, id)); };
    require(choose(prefix + "PRACTISE_SEQUENCE") == Action::practice, "Practice counted as competition");
    require(choose(prefix + "EQUIPMENT") == Action::equip, "Cannot change board before qualifying");
    menu.back();
    require(choose("ID_SAVE") == Action::save && choose("ID_LOAD") == Action::load &&
            choose("ID_CONTINUE") == Action::page, "Disk commands lost on Escape");
    if (!downhill) {
        require(choose(prefix + "RACE_SEQUENCE") == Action::compete, "Exhibition requested a qualifying ride");
        return;
    }
    require(choose(prefix + "RACE_SEQUENCE") == Action::page &&
            choose("ID_QUALIFICATION_METHOD_HALF_PIPE") == Action::qualify_pipe &&
            choose("ID_QUALIFICATION_METHOD_STADIUM_RAMP") == Action::qualify_air &&
            choose("ID_QUALIFICATION_METHOD_TIME_RACE") == Action::qualify_time &&
            choose("ID_QUALIFICATION_SKIP") == Action::skip, "Wrong qualifying method");
}

void check_player_draft(const Installation& game, const fs::path& root, const PlayerProfiles& profiles,
                        const fs::path& folder, MenuFont& font, MenuSprites& sprites, const MenuStrings& strings) {
    require(profiles.remember(folder), "Could not list the test player");
    ProfileMenu chooser(game, root, font, sprites, strings, Discipline::Downhill);
    require(chooser.initial_focus() == control(chooser, "ID_OK") &&
            !chooser.focus_bounds(control(chooser, "ID_DELETE_PLAYER")).isEmpty(),
            "Player chooser did not select the native profile");

    RaceMenu draft(game, root, font, sprites, strings, "ID_CREATE_PLAYER_SEQUENCE", false, chooser.names());
    const int forward = control(draft, "ID_OK");
    const int field = control(draft, "ID_PLAYER_1_NAME");
    draft.choose(field);
    QKeyEvent erase(QEvent::KeyPress, Qt::Key_Backspace, Qt::NoModifier);
    for (int i = 0; i < 9; ++i) draft.edit(erase);
    require(draft.new_player().name.empty() && draft.choose(forward) == RaceMenu::Action::update,
            "Empty player name reached equipment selection");
    draft.choose(field);
    QKeyEvent duplicate(QEvent::KeyPress, Qt::Key_unknown, Qt::NoModifier, "Probe");
    require(draft.edit(duplicate) == RaceMenu::KeyAction::typed &&
            draft.choose(forward) == RaceMenu::Action::update, "Accepted a listed player's exact name");
    draft.choose(field);
    draft.edit(erase);
    QKeyEvent change_case(QEvent::KeyPress, Qt::Key_unknown, Qt::NoModifier, "E");
    draft.edit(change_case);
    require(draft.choose(forward) == RaceMenu::Action::page && draft.back() == RaceMenu::Action::page &&
            draft.new_player().name == "ProbE", "Case-distinct draft was rejected or lost on Back");
    draft.choose(field);
    QKeyEvent slash(QEvent::KeyPress, Qt::Key_Slash, Qt::NoModifier, "/");
    require(draft.edit(slash) == RaceMenu::KeyAction::update && draft.new_player().name == "ProbE",
            "Profile input accepted a byte outside the editor mask");
    QKeyEvent digits(QEvent::KeyPress, Qt::Key_unknown, Qt::NoModifier, "123");
    QKeyEvent accented(QEvent::KeyPress, Qt::Key_unknown, Qt::NoModifier, QStringLiteral("ä"));
    require(draft.edit(digits) == RaceMenu::KeyAction::typed && draft.edit(accented) == RaceMenu::KeyAction::typed &&
            draft.new_player().name == "ProbE123ä", "Profile input rejected a Latin-1 ninth byte");
    QKeyEvent tenth(QEvent::KeyPress, Qt::Key_0, Qt::NoModifier, "0");
    require(draft.edit(tenth) == RaceMenu::KeyAction::update && draft.new_player().name == "ProbE123ä",
            "Profile input accepted a tenth byte");

    auto other = new_championship(game, root, 27, "Second", "data/characters/akiko/plrcnf.txt",
                                  "data/boards/board_1/boardcnf.txt");
    const auto second = folder.parent_path() / "Second";
    save_championship(second, other);
    require(profiles.remember(second), "Could not add another player");
    chooser.reload();
    require(chooser.open(nullptr)->player().career.human.name == "Probe",
            "Refreshing the list replaced the selected player with a more recent folder");

    require(profiles.forget(folder), "Could not remove the test player from the list");
    chooser.reload();
    require(chooser.open(nullptr)->player().career.human.name == "Second",
            "Removing the selected player did not activate the first remaining player");
    require(profiles.forget(second), "Could not remove the second player");
    require(!std::ranges::contains(chooser.names(), std::string_view{"Probe"}) &&
            profiles.read(folder).career.human.name == "Probe",
            "Forgetting a player kept the name reserved or removed the saved career");
}

void check_installed_players(const Installation& game, const fs::path& folder, const Championship& profile,
                             MenuFont& font, MenuSprites& sprites, const MenuStrings& strings) {
    const auto fixture = folder.parent_path() / "PlayerIndex";
    const auto copy_resource = [&](const std::string& key) {
        const auto file = fixture / key;
        if (fs::exists(file)) return;
        fs::create_directories(file.parent_path());
        fs::copy_file(game.require(key), file);
    };
    // The draft test has loaded the chooser artwork into the shared sprites.
    for (const auto* name : {"id_choose_player.txt", "menu_text_offsets.txt", "sequences/id_championship_sequence.txt"})
        copy_resource(std::string("supreme/main_menu/main_menu/") + name);
    const auto copy_equipment = [&](const CareerPlayer& rider) {
        copy_resource(career_character(rider));
        copy_resource(career_board(rider));
    };
    copy_equipment(profile.career.human);
    for (const auto& rider : profile.career.opponents) copy_equipment(rider);
    const auto saves = fixture / "saved_data";
    fs::create_directories(saves);
    const auto slot = saves / "savegame_41.sav";
    auto windows = profile.career;
    windows.human.name = "Inside";
    const auto saved_slot = encode_career(windows);
    std::ofstream(slot, std::ios::binary) << saved_slot;
    std::ofstream(saves / "savegame_42.sav") << "unreadable slot";
    const auto index = saves / "saved_players.txt";
    const auto write_index = [&](std::string_view version) {
        std::ofstream file(index);
        file << version << R"( {"41","Probe","42","Unready"})";
        file.close();
        require(bool(file), "Cannot write test player index");
    };
    const auto contents = [](const fs::path& path) {
        std::ifstream file(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>{file}, {});
    };
    write_index("005");
    const auto saved_index = contents(index);
    const Installation indexed(fixture);
    const PlayerProfiles profiles(indexed, fixture);
    require(profiles.remember(folder), "Could not list the native copy");
    ProfileMenu chooser(indexed, fixture, font, sprites, strings, Discipline::Downhill);
    const int forward = control(chooser, "ID_OK");
    const int remove = control(chooser, "ID_DELETE_PLAYER");
    require(std::ranges::count(chooser.names(), std::string_view{"Probe"}) == 2 &&
            std::ranges::contains(chooser.names(), std::string_view{"Unready"}),
            "Installed rows lost their index names or stopped reserving unreadable names");
    const auto first_row = int(chooser.page().controls.size());
    require(chooser.select_row(first_row) &&
            chooser.navigate(first_row, 0, 1) == first_row + 1, "Cannot select the colliding Windows row");
    chooser.reload();
    require(chooser.focus_bounds(remove).isEmpty() && !chooser.focus_bounds(forward).isEmpty(),
            "Reload selected the same-named native folder instead of the read-only slot");

    bool prompted = false;
    auto reply = QMessageBox::Cancel;
    QTimer answer;
    answer.setSingleShot(true);
    QObject::connect(&answer, &QTimer::timeout, [&] {
        if (auto* question = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            prompted = true;
            question->button(reply)->click();
        }
    });
    answer.start(0);
    require(!chooser.open(nullptr) && prompted && chooser.focus_bounds(remove).isEmpty() &&
            contents(slot) == saved_slot && contents(index) == saved_index,
            "Cancel opened a copy, changed the selected slot, or altered original data");

    write_index("004");
    chooser.reload();
    require(!chooser.warning().isEmpty() && !chooser.focus_bounds(remove).isEmpty() &&
            !chooser.focus_bounds(forward).isEmpty() && chooser.names() == std::vector<std::string>{"Probe"},
            "An invalid Windows index blocked the native player chooser");
    write_index("005");
    chooser.reload();
    require(!chooser.focus_bounds(remove).isEmpty(), "Restoring Windows slots displaced the same-named native player");

    prompted = false;
    reply = QMessageBox::Yes;
    answer.start(0);
    require(chooser.choose(nullptr, remove) == ProfileMenu::Action::update && prompted &&
            chooser.focus_bounds(remove).isEmpty() && !chooser.focus_bounds(forward).isEmpty() &&
            profiles.read(folder).career.human.name == "Probe" &&
            contents(slot) == saved_slot && contents(index) == saved_index,
            "Removing a native listing lost its save or failed to select the colliding original slot");
}

void check_loading(const ClubSession& session, const MenuStrings& strings) {
    const auto& player = session.player();
    const auto revision = player.revision;
    const auto seed = player.seed;
    const auto completed = player.career.completed;
    const auto check = [&](std::string_view action, std::string_view course, const char* title) {
        const auto loading = session.loading(strings, action);
        require(loading.course == course, "Loading preview chose a different venue from the ride");
        require(loading.event == strings.at("TEXT_ID_GET_READY_FOR") + " " + strings.at(title),
                "Loading preview announced the wrong event");
    };
    if (session.discipline() == Discipline::Downhill) {
        constexpr auto slope = "data/levels/forest/tracks/easy/resource_config.txt";
        check("practice", slope, "TEXT_ID_PRACTISE");
        check("time", slope, "TEXT_ID_QUALIFICATION");
        check("air", "data/levels/forest/ramp/resource_config.txt", "TEXT_ID_QUALIFICATION");
        check("pipe", "data/levels/forest/halfpipe/resource_config.txt", "TEXT_ID_QUALIFICATION");
        check("race", slope, "TEXT_ID_RACE");
    } else {
        const auto venue = session.discipline() == Discipline::BigAir
            ? "data/levels/alpine/ramp/resource_config.txt" : "data/levels/village/halfpipe/resource_config.txt";
        check("practice", venue, "TEXT_ID_PRACTISE");
        check("event", venue, "TEXT_ID_EVENT");
    }
    require(player.seed == seed && player.revision == revision && player.career.completed == completed &&
            !player.qualifier, "Previewing a ride advanced the club session");
}

void check_vue_background(const Installation& game) {
    // MainMenu_Background.HX has an Alaviuhu_Lod0 plane with no VUE track.
    // It must not prevent the authored background planes from loading.
    MenuFilms films;
    const MenuBackdrop backdrop(game, "mainmenu_background", films, nullptr, {});
    const auto sample = [&](int frame, int x, int y) {
        QImage pixel(1, 1, QImage::Format_ARGB32);
        pixel.fill(Qt::transparent);
        {
            QPainter painter(&pixel);
            painter.translate(-x, -y);
            backdrop.draw(painter, frame);
        }
        return pixel.pixelColor(0, 0);
    };

    // At the exit pose the red gradient has left the screen. The normal
    // ink-splash material has white RGB here even though its TGA alpha is zero.
    require(sample(65, 512, 384) == QColor(Qt::white), "The opaque VUE background dropped its zero-alpha RGB");
    const auto ink = sample(65, 1005, 675);
    require(ink.alpha() == 255 && ink.red() < 50 && ink.blue() > 70 && ink.blue() < 150,
            "The opaque VUE background lost its blue ink-splash detail");
    const auto gradient = sample(49, 512, 384);
    require(gradient.alpha() == 255 && gradient.red() > gradient.green() && gradient.green() < 200,
            "The animated VUE gradient did not blend over the background");
    const auto logo = sample(65, 80, 384);
    require(logo.alpha() == 255 && logo.red() > 100 && logo.green() < 80,
            "The tracked VUE logo did not remain in front of the background");
}

void check_board_quality(const Installation& game, const fs::path& root, const fs::path& overlay,
                         MenuFont& font, MenuSprites& sprites, const MenuStrings& strings, const Championship& profile) {
    constexpr auto page = "supreme/main_menu/main_menu/id_championship_equipment.txt";
    const auto board = fs::path(career_board(profile.career.human)).parent_path() / "menu_board_cnf.txt";
    const auto settings = read_settings(game.require(board.generic_string()));
    std::string appearance;
    for (const auto* key : {"tri_file", "mat_file", "logo_texture"})
        appearance += std::string(key) + " = \"" + text(settings, key) + "\";\n";
    std::ifstream original(game.require(page), std::ios::binary);
    const std::string layout{std::istreambuf_iterator<char>(original), std::istreambuf_iterator<char>()};
    constexpr std::string_view friction = "\"Friction\"";
    const auto property = layout.find(friction);
    require(property != layout.npos, "Equipment layout has no Friction property");

    const auto write = [](const fs::path& path, std::string_view contents) {
        std::ofstream file(path, std::ios::binary);
        file << contents;
        file.close();
        require(bool(file), "Cannot write board quality overlay");
    };
    fs::create_directories((overlay / page).parent_path());
    fs::create_directories((overlay / board).parent_path());
    write(overlay / page, layout);
    write(overlay / board, appearance);
    const Installation modified(root, {overlay});

    const auto preview = [&] {
        RaceMenu equipment(modified, font, sprites, strings, profile, Discipline::Downhill);
        QImage result(1024, 768, QImage::Format_ARGB32);
        result.fill(Qt::transparent);
        {
            QPainter painter(&result);
            equipment.draw(painter, -1, 0, true);
        }
        return result;
    };
    const auto defaults = preview();
    write(overlay / board, appearance + "sidecut_radius = 1; friction = 2; flexibility = 3;");
    require(preview() == defaults, "Missing board ratings did not default to 1, 2 and 3");
    write(overlay / board, appearance + "sidecut_radius = 0; friction = 5;");
    require(preview() != defaults, "Board rating endpoints did not affect the bars");

    const auto reject_quality = [&](std::string_view expected) {
        try {
            RaceMenu equipment(modified, font, sprites, strings, profile, Discipline::Downhill);
        } catch (const std::runtime_error& error) {
            require(error.what() == expected, "Unexpected failure preparing board quality bars");
            return;
        }
        throw std::logic_error("Accepted invalid board quality");
    };
    for (const auto* amount : {"-1", "6", "1.5"}) {
        write(overlay / board, appearance + "friction = " + amount + ';');
        reject_quality("Invalid board quality: Friction");
    }
    write(overlay / board, appearance + "friction = \"broken\";");
    reject_quality("Invalid numeric value for friction");

    write(overlay / board, appearance + "friction = 2; Unlisted_Rating = 2;");
    for (std::string_view invalid : {"friction", "Unlisted_Rating"}) {
        auto edited = layout;
        edited.replace(property + 1, friction.size() - 2, invalid);
        write(overlay / page, edited);
        reject_quality("Illegal board quality property: " + std::string(invalid));
    }
}

void check_installation(const fs::path& root, const fs::path& folder) {
    const Installation game(root);
    check_vue_background(game);
    MenuSprites sprites;
    MenuFont font(game, {});
    const auto strings = menu_captions(game);
    check_captions(game, font, strings);
    check_track_captions(game, root, folder.parent_path() / "TrackCaptions", strings);
    check_results_heading(game, folder.parent_path() / "ResultsHall", font, sprites, strings);
    check_character_description_layout(game, font);
    check_rider_preview(game, strings);
    check_selector_lighting(root, folder.parent_path() / "SelectorLighting");
    const PlayerProfiles profiles(game, root);
    auto profile = new_championship(game, root, 26, "Probe", "data/characters/akiko/plrcnf.txt",
                                    "data/boards/board_1/boardcnf.txt");
    {
        // Even an enabled Back button is not a qualifying method.
        QSettings("boarderzone-native", "viewer").setValue("originalMenu/qualificationMode", "ID_BACK");
        ClubMenu methods(game, font, sprites, strings, profile, Discipline::Downhill);
        methods.qualification();
        require(methods.initial_focus() == target(methods, "ID_QUALIFICATION_METHOD_HALF_PIPE"),
                "Invalid saved method focused Back instead of falling back to Half Pipe");
        methods.choose(target(methods, "ID_QUALIFICATION_METHOD_TIME_RACE"));
        require(methods.back() == Action::page &&
                methods.choose(target(methods, "ID_CHAMPIONSHIP_RACE_SEQUENCE")) == Action::page &&
                methods.initial_focus() == target(methods, "ID_QUALIFICATION_METHOD_TIME_RACE"),
                "Escape did not return to the club or preserved the wrong method");

        ClubMenu next(game, font, sprites, strings, profile, Discipline::Downhill);
        next.choose(target(next, "ID_CHAMPIONSHIP_RACE_SEQUENCE"));
        require(next.initial_focus() == target(next, "ID_QUALIFICATION_METHOD_TIME_RACE"),
                "Back or rebuilding the club lost the preferred qualifying ride");
        next.choose(target(next, "ID_QUALIFICATION_SKIP"));

        ClubMenu following(game, font, sprites, strings, profile, Discipline::Downhill);
        following.qualification();
        require(following.initial_focus() == target(following, "ID_QUALIFICATION_SKIP"),
                "Next Race ignored the most recent choice to skip qualifying");
    }
    constexpr std::array disciplines{Discipline::Downhill, Discipline::BigAir, Discipline::Halfpipe};
    for (auto discipline : disciplines) {
        auto player = profile;
        for (int club = 1; club <= 3; ++club) {
            require(player.career.human.standings.at(std::size_t(discipline)).club == club, "Wrong club fixture");
            check_club(game, font, sprites, strings, player, discipline);
            if (club == 3) break;
            for (int round = 0; round < 3; ++round) {
                auto order = race_grid(player.career, discipline);
                std::ranges::iter_swap(order.begin(), std::ranges::find(order, player.career.opponents.size()));
                award_race(player.career, order, player.seed, player.standings, discipline);
            }
        }
    }

    // Forest downhill qualifiers must not follow the independent Exhibition clubs.
    profile.career.completed[0] = 1;
    profile.career.human.standings[2].club = 3;
    save_championship(folder, profile);
    check_player_draft(game, root, profiles, folder, font, sprites, strings);
    check_installed_players(game, folder, profile, font, sprites, strings);
    check_board_quality(game, root, folder.parent_path() / "BoardQuality", font, sprites, strings, profile);
    for (auto discipline : disciplines) {
        ClubSession session(game, root, profiles, folder, discipline);
        check_loading(session, strings);
        const auto fitted = career_board(session.player().career.human);
        RaceMenu equipment(game, font, sprites, strings, session.player(), discipline);
        require(equipment.new_player().board == fitted, "Wrong initial board");
        equipment.choose(target(equipment, "Board_Prev"));
        require(equipment.new_player().board != fitted, "Previous board failed to wrap");
        equipment.choose(target(equipment, "Board_Next"));
        require(equipment.new_player().board == fitted, "Board wrap changed selection");
        equipment.choose(target(equipment, "Board_Next"));
        equipment.choose(target(equipment, "ID_STANCE_SELECTION_GOOFY"));
        const auto exit = discipline == Discipline::BigAir ? equipment.back() : equipment.choose(target(equipment, "ID_BACK"));
        require(exit == RaceMenu::Action::play, "Equipment left uncommitted");
        session.equip(equipment.new_player());
        require(career_board(profiles.read(folder).career.human) == equipment.new_player().board, "Lost fitted board");
        const auto practice = session.arguments("practice");
        const auto event = session.arguments(discipline == Discipline::Downhill ? "race" : "event");
        const auto pipe = discipline == Discipline::Halfpipe;
        require(practice.contains("--goofy") && !practice.contains("--record-book") && event.contains("--record-book") &&
                practice.at(2) == (discipline == Discipline::Downhill ? "practice" : pipe ? "pipe-practice" : "air-practice") &&
                event.at(2) == (discipline == Discipline::Downhill ? "race" : pipe ? "pipe-event" : "air-event"),
                "Wrong launch discipline, stance or record book");
    }
    ClubSession current(game, root, profiles, folder, Discipline::Downhill);
    ClubSession stale(game, root, profiles, folder, Discipline::Downhill);
    const auto seed = current.player().seed;
    current.skip_qualification();
    reject([&] { stale.save(); });
    reject([&] { ClubSession(game, root, profiles, folder, Discipline::BigAir); });
    stale.refresh();
    require(stale.player().qualifier == Qualifier::Skip && stale.player().seed == seed,
            "Interrupted qualifying lost its grid or changed the lighting draw");
    ClubMenu qualified(game, font, sprites, strings, stale.player(), Discipline::Downhill);
    require(qualified.focus_bounds(control(qualified, "ID_CHAMPIONSHIP_EQUIPMENT")).isEmpty() &&
            qualified.choose(target(qualified, "ID_CHAMPIONSHIP_RACE_SEQUENCE")) == Action::race,
            "Qualified rider can change boards or must qualify again");
    check_failed_next_exhibition(root, folder.parent_path() / "FailedNextExhibition", strings, font, sprites);
}
} // namespace

int main(int argc, char** argv) try {
    QApplication app(argc, argv);
    QTemporaryDir temporary;
    if (!temporary.isValid() || argc != 2) return 1;
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, temporary.path());
    qputenv("XDG_DATA_HOME", temporary.path().toUtf8());
    const fs::path work(temporary.path().toStdString());
    fs::path root = fs::canonical(argv[1]);
    if (!fs::is_directory(root)) {
        import_game(root, work / "Game", {});
        root = work / "Game";
    }
    check_installation(root, work / "Player");
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
