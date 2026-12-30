#include "club_event.hpp"
#include "club_menu.hpp"
#include "club_session.hpp"
#include "judged_ride.hpp"
#include "live_ride.hpp"
#include "menu_model.hpp"
#include "menu_results.hpp"
#include "menu_view.hpp"
#include "club_stage.hpp"
#include "profile_menu.hpp"
#include "race_field.hpp"
#include "race_menu.hpp"
#include <QAbstractButton>
#include <QApplication>
#include <QDialog>
#include <QKeyEvent>
#include <QMessageBox>
#include <QMouseEvent>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>
#include <algorithm>
#include <array>
#include <cmath>
#include <exception>
#include <fstream>
#include <iostream>
#include <iterator>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <utility>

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

void check_hall_heading(const Installation& game, const fs::path& fixture, MenuFont& font,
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
    const MenuResults hall(Installation(fixture), strings, font, control, {}, course);
    const auto name = glyph("W"), place = glyph("I");
    require(name != place && header(hall) == place, "The Hall of Fame must start with the place column");
}

void check_club_table_tones(MenuFont& font) {
    using Tint = std::array<float, 3>;
    constexpr Tint white{1, 1, 1}, player{.937f, .6235f, .003f}, top{.8f, 1, .8f}, bottom{1, .8f, .8f};
    const MenuStrings strings{{"TEXT_ID_POS", "Pos"}, {"TEXT_ID_NAME", "Name"}, {"TEXT_ID_POINTS", "Points"}};
    const MenuSelectionControl control{.max_visible = 10};
    const MenuSprites sprites;
    const auto check = [&](std::initializer_list<Tint> tones) {
        Championship profile;
        profile.career.opponents.resize(tones.size() - 1);
        std::vector<std::vector<std::string>> rows{{"Pos", "Name", "Points"}};
        std::vector<std::vector<std::string>> ceremony_rows;
        auto ranking = nlohmann::json::array();
        for (std::size_t rank = 0; rank < tones.size(); ++rank) {
            auto& rider = rank == 0 ? profile.career.human : profile.career.opponents[rank - 1];
            rider.name = rank == 0 || rank + 1 == tones.size() ? "M" : "W";
            const auto points = int(tones.size() - rank);
            rider.standings[0].points = points;
            ranking.push_back({{"name", rider.name}, {"points", points}});
            rows.push_back({std::to_string(rank + 1), rider.name, std::to_string(points)});
            ceremony_rows.push_back({rider.name, std::to_string(points)});
        }
        const auto render = [&](const MenuResults& table) {
            QImage image(300, 400, QImage::Format_ARGB32);
            image.fill(Qt::transparent);
            QPainter painter(&image);
            table.draw(painter, font, sprites, control, 0, true);
            painter.end();
            return image;
        };
        const auto plain = render(MenuResults(font, control, std::move(rows), 0));
        const auto club = render(MenuResults(strings, font, control, profile, Discipline::Downhill));
        const auto plain_ceremony = render(MenuResults(font, control, std::move(ceremony_rows), 0));
        const auto ceremony = render(MenuResults(font, control, nlohmann::json{
            {"ranking", std::move(ranking)}, {"standing", 1}}));
        const auto check_row = [](const QImage& plain, const QImage& table, std::size_t row, const Tint& expected) {
            bool ink = false;
            for (int y = 40 * int(row); y < 40 * int(row + 1); ++y) {
                for (int x = 0; x < plain.width(); ++x) {
                    const auto base = plain.pixel(x, y);
                    const auto colored = table.pixel(x, y);
                    require(qAlpha(base) == qAlpha(colored), "The standings drew different cells from the reference row");
                    if (qAlpha(base) != 255) continue;
                    ink = true;
                    require(qAlpha(colored) == 255 &&
                            std::abs(qRed(colored) - std::lround(qRed(base) * expected[0])) <= 1 &&
                            std::abs(qGreen(colored) - std::lround(qGreen(base) * expected[1])) <= 1 &&
                            std::abs(qBlue(colored) - std::lround(qBlue(base) * expected[2])) <= 1,
                            "A club rider was drawn with the wrong standings tint");
                }
            }
            require(ink, "The standings fixture did not actually draw the tested row");
        };
        check_row(plain, club, 0, white);
        std::size_t row = 0;
        for (const auto& tone : tones) {
            check_row(plain_ceremony, ceremony, row, tone);
            check_row(plain, club, ++row, tone);
        }
    };
    // A namesake inherits the player's accent, including in the relegation band.
    check({player, top, top, white, white, white, bottom, bottom, player});
    // In a four-rider club, the top band takes precedence when both apply.
    check({player, top, top, player});
}

ClubEventResult finish_exhibition_with_default_judges(const RoundResult& round) {
    const nlohmann::json report{
        {"ride", {{"menu_action", "ID_IN_GAME_NEXT_EXHIBITION"}}},
        {"round", round_summary(round)},
        {"defaulted_file", "data/levels/village/ramp/easy/ai_oee_club_3_config.txt"},
        {"results", nlohmann::json::array({{{"human", true}, {"name", "Probe"}, {"score", 21.5},
                                          {"components", {15, 0, 0, 6.5}}}})}
    };
    bool extra_dialog = false;
    QTimer close_dialog;
    close_dialog.setSingleShot(true);
    QObject::connect(&close_dialog, &QTimer::timeout, [&] {
        if (auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget())) {
            extra_dialog = true;
            dialog->reject();
        }
    });
    close_dialog.start(0);
    const auto result = finish_club_event(nullptr, Discipline::BigAir, report);
    close_dialog.stop();
    require(!extra_dialog && result.message.contains("21.50"),
            "Default Exhibition judges interrupted Next Event or lost the score after the ceremony");
    return result;
}

void check_next_race_return(const Installation& game, const fs::path& root, const PlayerProfiles& profiles,
                            const fs::path& folder, MenuFont& font, MenuSprites& sprites, const MenuStrings& strings) {
    auto player = new_championship(game, root, 26, "Downhill Return", "data/characters/akiko/plrcnf.txt",
                                   "data/boards/board_1/boardcnf.txt");
    constexpr auto next_race = "ID_CHAMPIONSHIP_RACE_SEQUENCE";
    constexpr auto time_race = "ID_QUALIFICATION_METHOD_TIME_RACE";
    ClubMenu alpine(game, font, sprites, strings, player, Discipline::Downhill);
    require(alpine.choose(target(alpine, next_race)) == Action::page &&
            alpine.choose(target(alpine, time_race)) == Action::qualify_time, "Could not select timed qualifying");
    player.qualify_for_race(game, Qualifier::Time, {.seconds = 23, .finished = true, .finish_seconds = 23});
    save_championship(folder, player);
    ClubSession session(game, root, profiles, folder, Discipline::Downhill);

    auto order = player.grid.order;
    std::ranges::iter_swap(std::ranges::find(order, player.career.opponents.size()), order.end() - 1);
    const auto round = player.finish_race(order);
    require(round.place == int(order.size()) && round.points == 0 && !round.ceremony, "Expected a first-round defeat");
    save_championship(folder, player);

    auto [menu, destination] = resume_club(game, font, sprites, strings, session, "ID_IN_GAME_NEXT_RACE");
    require(destination == ClubResume::Target::club && menu &&
            menu->page().title_id == "ID_LABEL_CHAMPIONSHIP_MENU_1_HEADLINE",
            "Results Next Race did not return to the club page after a defeat");
    const auto track = control(*menu, "TEXT_ID_CHAMPIONSHIP_PLAYER_INFO_TRACK_NAME");
    require(menu->page().controls[track].label == strings.at("TEXT_ID_TRACK") + " : " +
                                                 strings.at("TEXT_ID_Forest_Tracks_Easy") &&
            menu->choose(target(*menu, "ID_CHAMPIONSHIP_EQUIPMENT")) == Action::equip,
            "The returned club did not show the next venue or unlock equipment selection");
    require(menu->choose(target(*menu, next_race)) == Action::page &&
            menu->initial_focus() == target(*menu, time_race),
            "Club Next Race did not open the chooser with the remembered method");
}

void check_downhill_ride_quit(const Installation& game, const fs::path& root, const PlayerProfiles& profiles,
                              const fs::path& folder, MenuFont& font, MenuSprites& sprites, const MenuStrings& strings) {
    const auto pause = menu_selection_page(game, strings, "ID_CHAMPIONSHIP_IN_GAME_MENU");
    const auto quit = std::ranges::find(pause.controls, std::string_view("ID_QUIT_CHAMPIONSHIP"), &MenuSelectionControl::id);
    require(quit != pause.controls.end(), "The live downhill menu has no Quit Championship action");

    fs::create_directory(folder);
    for (const unsigned completed : {0u, 2u}) {
        const auto directory = folder / (completed ? "Third" : "First");
        auto player = new_championship(game, root, 26, "Downhill Quit", "data/characters/akiko/plrcnf.txt",
                                       "data/boards/board_1/boardcnf.txt");
        for (unsigned i = 0; i < completed; ++i) {
            player.skip_qualification(game);
            player.finish_race(player.grid.order);
        }
        save_championship(directory, player);
        ClubSession session(game, root, profiles, directory, Discipline::Downhill);
        session.skip_qualification();
        auto race = profiles.read(directory);
        const auto& rider = race.career.human;
        LiveRide human(game, race.course(), career_character(rider), career_board(rider), race.lighting);
        RaceField field(game, race, human);
        field.step_live({}, false);
        require(human.frame().tick == 1 && field.results().empty(), "Quit requires a live unsettled race");

        // Confirmed Quit bypasses retirement scoring but still consumes this race.
        field.end_round(RaceField::End::quit);
        const auto round = field.commit(race);
        require(round.points == 0 && round.ceremony == (completed == 2) &&
                (!round.ceremony || (!round.ranking.empty() && round.ranking.back().name == rider.name &&
                                     rider.standings[0].club == 1)),
                "Quit lost the third-race ceremony or changed the last-place rider's club");
        save_championship(directory, race);
        const auto result = finish_club_event(nullptr, Discipline::Downhill,
                                              {{"ride", {{"menu_action", quit->id}}}, {"round", round_summary(round)}});
        auto [menu, destination] = resume_club(game, font, sprites, strings, session, result.next_action);
        require(destination == ClubResume::Target::home && !menu && !session.player().qualifier &&
                session.player().career.completed[0] == (completed == 2 ? 0u : 1u),
                "Quit Championship failed to return home with the settled race or ceremony");
    }
}

void check_downhill_standings_reentry(const Installation& game, const fs::path& root, const PlayerProfiles& profiles,
                                      const fs::path& folder, MenuFont& font, MenuSprites& sprites,
                                      const MenuStrings& strings) {
    constexpr auto downhill = Discipline::Downhill;
    constexpr auto reset_option = "--reopen-downhill-standings";
    constexpr std::size_t rival = 0, human = 1;
    const auto leader = [](const Championship& player) {
        return club_ranking(player.career, downhill, player.standings).front();
    };

    Championship player;
    player.career.human = {"Downhill Ties", "Akiko", "Board_1"};
    player.career.opponents.push_back({"Rival", "Akiko", "Board_1"});
    save_championship(folder, player);
    {
        ClubSession session(game, root, profiles, folder, downhill);
        for (const auto& order : std::array{std::array{human, rival}, std::array{rival, human}}) {
            auto child = load_championship(folder);
            child.skip_qualification(game);
            require(child.finish_race(order).standing == 1, "A tied race lost the previous round's leader");
            save_championship(folder, child);
            auto [menu, destination] = resume_club(game, font, sprites, strings, session, "ID_IN_GAME_NEXT_RACE");
            require(destination == ClubResume::Target::club && menu && leader(session.player()) == human &&
                    !session.arguments("time", QApplication::primaryScreen()).contains(reset_option),
                    "Next Race reopened the club instead of continuing the previous standings");
        }
        require(session.player().career.human.standings[0].points == 16 &&
                session.player().career.opponents[0].standings[0].points == 16,
                "Expected an exact tie after swapping first and second place");
        session.skip_qualification();
        session.save();
    }

    ClubSession reopened(game, root, profiles, folder, downhill);
    const auto saved = load_championship(folder);
    require(leader(saved) == human && leader(reopened.player()) == rival && saved.revision == reopened.player().revision &&
            reopened.player().qualifier == Qualifier::Skip && reopened.player().grid.order == saved.grid.order,
            "Fresh entry did not rebuild the tie without changing the saved revision or staged grid");
    auto [menu, destination] = resume_club(game, font, sprites, strings, reopened, "ID_IN_GAME_QUIT_GAME");
    const auto arguments = reopened.arguments("race", QApplication::primaryScreen());
    const auto reset = arguments.indexOf(reset_option);
    require(destination == ClubResume::Target::club && menu && leader(reopened.player()) == rival &&
            reset >= 0 && arguments.value(reset + 1) == QString::number(saved.revision),
            "Returning without a new snapshot lost the fresh tie order before the next race launch");
    reopened.save();
    require(leader(load_championship(folder)) == rival &&
            !reopened.arguments("race", QApplication::primaryScreen()).contains(reset_option),
            "Saving the reopened table did not publish its order or retire the child handoff");
}

void check_next_exhibition_return(const Installation& game, const fs::path& root, const PlayerProfiles& profiles,
                                  const fs::path& folder, MenuFont& font, MenuSprites& sprites, const MenuStrings& strings) {
    constexpr auto discipline = Discipline::BigAir;
    auto player = new_championship(game, root, 26, "Exhibition Return", "data/characters/akiko/plrcnf.txt",
                                   "data/boards/board_1/boardcnf.txt");
    save_championship(folder, player);
    ClubSession session(game, root, profiles, folder, discipline);

    auto order = race_grid(player.career, discipline);
    std::ranges::iter_swap(order.begin(), std::ranges::find(order, player.career.opponents.size()));
    const auto round = award_race(player.career, order, player.seed, player.standings, discipline);
    require(round.place == 1 && round.points > 0 && !round.ceremony, "Expected a first-event win");
    save_championship(folder, player);

    constexpr auto compete = "ID_OEE_RACE_SEQUENCE";
    constexpr auto venue = "TEXT_ID_OEE_PLAYER_INFO_TRACK_NAME";
    constexpr auto points = "TEXT_ID_OEE_PLAYER_INFO_OEE_POINTS";
    auto [menu, destination] = resume_club(game, font, sprites, strings, session, "ID_IN_GAME_NEXT_EXHIBITION");
    require(destination == ClubResume::Target::club && menu &&
            menu->page().title_id == "ID_LABEL_ONE_EVENT_EXHIBITION_1_HEADLINE",
            "Next Event launched another ride or left the current club after the first event");
    const auto updated_track = strings.at("TEXT_ID_TRACK") + " : " + strings.at("TEXT_ID_Alpine_Ramp_Easy") + " (2 / 3)";
    require(menu->page().controls[control(*menu, venue)].label == updated_track &&
            menu->page().controls[control(*menu, points)].label ==
                strings.at("TEXT_ID_POINTS") + " : " + std::to_string(round.points) &&
            menu->initial_focus() == target(*menu, compete),
            "The returned club lost the settled points, event number or Compete focus");
    require(menu->choose(target(*menu, "ID_OEE_PRACTISE_SEQUENCE")) == Action::practice,
            "The returned club should still allow practice");
    auto [after_practice, practice_destination] = resume_club(game, font, sprites, strings, session, "ID_IN_GAME_QUIT_GAME");
    require(practice_destination == ClubResume::Target::club && after_practice &&
            after_practice->page().controls[control(*after_practice, venue)].label == updated_track &&
            after_practice->choose(target(*after_practice, compete)) == Action::compete,
            "Quitting Practice left Exhibition or changed the next competition");
}

void check_next_exhibition_after_transfer(const fs::path& root, const fs::path& work, const MenuStrings& strings,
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
    auto order = race_grid(player.career, Discipline::BigAir);
    std::rotate(order.begin(), order.end() - 1, order.end());
    const auto round = award_race(player.career, order, player.seed, player.standings, Discipline::BigAir);
    require(round.ceremony && round.standing == 4 && ceremony_club(round.previous_club, round.standing) == 3,
            "A four-rider top club should keep the original ceremony wording at the transfer boundary");
    save_championship(folder, player);

    const auto result = finish_exhibition_with_default_judges(round);
    auto [menu, destination] = resume_club(game, font, sprites, strings, session, result.next_action);
    require(destination == ClubResume::Target::club && menu &&
            old.page().title_id == "ID_LABEL_ONE_EVENT_EXHIBITION_3_HEADLINE" &&
            menu->page().title_id == "ID_LABEL_ONE_EVENT_EXHIBITION_2_HEADLINE" &&
            menu->initial_focus() == target(*menu, "ID_OEE_RACE_SEQUENCE"),
            "Next Event did not stay in the new club after relegation");
    const auto track = control(*menu, "TEXT_ID_OEE_PLAYER_INFO_TRACK_NAME");
    require(menu->page().controls[track].label ==
                strings.at("TEXT_ID_TRACK") + " : " + strings.at("TEXT_ID_Forest_Ramp_Easy") + " (1 / 3)" &&
            menu->choose(target(*menu, "ID_OEE_RACE_SEQUENCE")) == Action::compete,
            "The new club did not offer its first event after the ceremony");
    const auto loading = session.loading(strings, "event");
    require(loading.course == venue, "Compete used the old club's venue after relegation");
    reject([&] { MenuLoadingScreen(game, font, loading); });

    const auto saved = profiles.read(folder);
    require(saved.revision == player.revision && saved.seed == player.seed &&
            saved.career.completed == std::array<std::uint32_t, 4>{1, 41, 0, 1} &&
            saved.career.human.standings == std::array{ClubStanding{7, 1}, ClubStanding{0, 2}, ClubStanding{14, 1}},
            "Failed next event lost the completed round or altered another series");
    auto [quit_menu, quit_destination] = resume_club(game, font, sprites, strings, session, "ID_QUIT_OEE");
    require(quit_destination == ClubResume::Target::home && !quit_menu,
            "Quitting Exhibition after settlement should go to the main menu, not the player chooser");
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
    ProfileMenu chooser(game, root, font, sprites, strings, Discipline::Downhill, {});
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
    const auto selected = chooser.selected_path();
    require(selected == folder, "Refreshing the list replaced the selected player with a newer folder");
    const int first_row = int(chooser.page().controls.size());
    require(chooser.select_row(first_row + 1) && chooser.open(nullptr)->player().career.human.name == "Second",
            "Changing the active row reopened the previous player");
    chooser.reload();
    require(chooser.selected_path() == second && chooser.select_row(first_row) && chooser.selected_path() == folder,
            "Opening the second player reordered the list or lost the active player on return");

    ProfileMenu exhibition(game, root, font, sprites, strings, Discipline::Halfpipe, selected);
    auto session = exhibition.open(nullptr);
    require(session && session->discipline() == Discipline::Halfpipe &&
            session->player().career.human.name == "Probe",
            "Changing disciplines replaced the selected player with a more recent folder");

    const int remove = control(exhibition, "ID_DELETE_PLAYER");
    QTimer::singleShot(0, [] {
        if (auto* question = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
            question->button(QMessageBox::Yes)->click();
    });
    require(exhibition.choose(nullptr, remove) == ProfileMenu::Action::refocus &&
            exhibition.selected_path() == second && !exhibition.focus_bounds(remove).isEmpty(),
            "Removing a player left Delete focused on the surviving native player");
    require(exhibition.initial_focus() == control(exhibition, "ID_OK") &&
            exhibition.choose(nullptr, exhibition.initial_focus()) == ProfileMenu::Action::open &&
            exhibition.open(nullptr)->player().career.human.name == "Second",
            "Activating the preferred button after removal did not open the survivor");
    ProfileMenu reopened(game, root, font, sprites, strings, Discipline::Downhill, selected);
    require(reopened.open(nullptr)->player().career.human.name == "Second" &&
            !std::ranges::contains(reopened.names(), std::string_view{"Probe"}) &&
            profiles.read(folder).career.human.name == "Probe",
            "Reopening restored a removed player, kept its name reserved or lost its saved career");
    require(profiles.forget(second), "Could not remove the second player");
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
    for (const auto* kind : {"characters", "boards"}) {
        const auto prefix = "data/" + std::string(kind) + '/';
        const bool characters = std::string_view(kind) == "characters";
        const auto types = prefix + (characters ? "player_types.txt" : "board_types.txt");
        copy_resource(types);
        for (const auto& entry : read_settings(game.require(types)))
            copy_resource(resource_key(text(entry.children, characters ? "player_config_file" : "board_config_file")));
    }
    copy_resource("data/general/ai_plr_config.txt");
    const auto saves = fixture / "Saved_Data";
    fs::create_directories(saves);
    const auto slot = saves / "Savegame_41.SAV";
    const auto corrupt = saves / "savegame_42.sav";
    const auto missing = saves / "savegame_43.sav";
    const auto late_save = saves / "Savegame_43.SAV";
    const auto duplicate = saves / "savegame_44.sav";
    auto windows = profile.career;
    windows.human.name = "Inside";
    windows.completed = {1, 41, 2, 1};
    windows.human.standings[0].points = 12;
    auto promoted = std::ranges::find_if(windows.opponents, [](const auto& rider) {
        return rider.standings[0].club == 2;
    });
    std::swap(windows.human.standings[0].club, promoted->standings[0].club);
    auto earned = read_unlocks(game);
    promote_unlocks(earned, 2);
    earned.levels[0] = false;
    write_windows_unlocks(saves, earned, read_course_defaults(game));
    // A copied native mask supplies availability, not the player's name.
    const auto mask = saves / "track-mask.txt";
    earned.track_mask ^= 4u;
    const auto saved_mask = std::to_string(earned.track_mask) + '\n';
    std::ofstream(mask, std::ios::binary) << saved_mask;
    const auto saved_slot = encode_career(windows);
    std::ofstream(slot, std::ios::binary) << saved_slot;
    std::ofstream(corrupt, std::ios::binary) << "unreadable slot";
    auto other_windows = windows;
    other_windows.human.standings[0].points = 22;
    const auto saved_duplicate = encode_career(other_windows);
    std::ofstream(duplicate, std::ios::binary) << saved_duplicate;
    const auto index = saves / "Saved_Players.txt";
    const auto write_index = [&](std::string_view version) {
        std::ofstream file(index);
        file << version << R"( {"41","Probe","42","Unready","43","Waiting","44","Probe"})";
        file.close();
        require(bool(file), "Cannot write test player index");
    };
    const auto contents = [](const fs::path& path) {
        std::ifstream file(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>{file}, {});
    };
    const Installation indexed(fixture);
    const auto saved_board_file = indexed.require("saved_data/available_boards.txt");
    const auto saved_level_file = indexed.require("saved_data/available_levels.txt");
    const auto saved_boards = contents(saved_board_file);
    const auto saved_levels = contents(saved_level_file);
    const PlayerProfiles profiles(indexed, fixture);
    require(profiles.remember(folder), "Could not list the native copy");
    CareerRosterCursor roster_cursor;
    ProfileMenu chooser(indexed, fixture, font, sprites, strings, Discipline::Downhill, {}, &roster_cursor);
    require(chooser.names() == std::vector<std::string>{"Probe"}, "An unindexed Windows slot became selectable");
    write_index("005");
    const auto saved_index = contents(index);
    chooser.reload();
    const int forward = control(chooser, "ID_OK");
    const int remove = control(chooser, "ID_DELETE_PLAYER");
    require(std::ranges::count(chooser.names(), std::string_view{"Probe"}) == 3 &&
            std::ranges::contains(chooser.names(), std::string_view{"Unready"}),
            "Installed rows lost their index names or stopped reserving unreadable names");
    const auto first_row = int(chooser.page().controls.size());
    require(chooser.select_row(first_row) &&
            chooser.navigate(first_row, 0, 1) == first_row + 1, "Cannot select the colliding Windows row");
    const auto first_slot = chooser.selected_path();
    require(chooser.navigate(first_row + 1, 0, 1) == first_row + 2 &&
            chooser.navigate(first_row + 2, 0, 1) == first_row + 3 &&
            chooser.selected_path().filename() == duplicate.filename(),
            "The second Windows slot with the same name cannot be selected");
    const auto duplicate_path = chooser.selected_path();
    chooser.reload();
    require(chooser.selected_path() == duplicate_path &&
            chooser.navigate(first_row + 3, 0, -1) == first_row + 2 &&
            chooser.navigate(first_row + 2, 0, -1) == first_row + 1,
            "Refreshing duplicate Windows names selected the wrong slot");
    chooser.reload();
    require(chooser.selected_path() == first_slot && chooser.focus_bounds(remove).isEmpty() &&
            !chooser.focus_bounds(forward).isEmpty(),
            "Reload selected the same-named native folder instead of the read-only slot");

    bool prompted = false;
    bool save_during_confirmation = false;
    QString question_text;
    auto reply = QMessageBox::Cancel;
    QTimer answer;
    answer.setSingleShot(true);
    QObject::connect(&answer, &QTimer::timeout, [&] {
        if (auto* question = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            prompted = true;
            question_text = question->text();
            if (save_during_confirmation) std::ofstream(late_save, std::ios::binary) << saved_slot;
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
    prompted = false;
    reply = QMessageBox::Yes;
    answer.start(0);
    require(chooser.choose(nullptr, remove) == ProfileMenu::Action::refocus && prompted &&
            chooser.selected_path().empty() && chooser.focus_bounds(remove).isEmpty() &&
            chooser.focus_bounds(forward).isEmpty() &&
            chooser.choose(nullptr, chooser.initial_focus()) == ProfileMenu::Action::create,
            "Removing the last player did not offer to create a player");
    require(profiles.remember(folder), "Could not restore the saved native player");
    reply = QMessageBox::Cancel;
    write_index("005");
    chooser.reload();
    require(!chooser.focus_bounds(remove).isEmpty(), "Restoring Windows slots displaced the same-named native player");

    prompted = false;
    answer.start(0);
    require(chooser.choose(nullptr, remove) == ProfileMenu::Action::update && prompted &&
            !chooser.focus_bounds(remove).isEmpty() &&
            std::ranges::count(chooser.names(), std::string_view{"Probe"}) == 3,
            "Cancelling removal changed the selected player or released its name");

    prompted = false;
    reply = QMessageBox::Yes;
    answer.start(0);
    require(chooser.choose(nullptr, remove) == ProfileMenu::Action::refocus && prompted &&
            chooser.selected_path() == first_slot &&
            chooser.focus_bounds(remove).isEmpty() && !chooser.focus_bounds(forward).isEmpty() &&
            profiles.read(folder).career.human.name == "Probe" &&
            contents(slot) == saved_slot && contents(index) == saved_index,
            "Removing a native listing lost its save or failed to select the colliding original slot");

    prompted = false;
    require(chooser.choose(nullptr, chooser.initial_focus()) == ProfileMenu::Action::open,
            "Cannot resume the Windows season");
    answer.start(0);
    auto session = chooser.open(nullptr);
    windows.human.name = "Probe";
    require(prompted && session && session->player().career == windows && session->player().unlocks == earned,
            "Import lost the indexed player, earned unlocks or season progress");
    ClubMenu club(game, font, sprites, strings, session->player(), Discipline::Downhill);
    require(club.choose(target(club, "ID_CHAMPIONSHIP_EQUIPMENT")) == Action::equip,
            "The imported season cannot reach Equipment");
    RaceMenu equipment(game, font, sprites, strings, session->player(), Discipline::Downhill);
    const auto& promotion_board = earned.boards.at(4).first;
    const auto equipped = "data/boards/" + resource_key(promotion_board) + "/boardcnf.txt";
    for (std::size_t i = 0; i < earned.boards.size() && equipment.new_player().board != equipped; ++i)
        equipment.choose(target(equipment, "Board_Next"));
    require(equipment.new_player().board == equipped && equipment.back() == RaceMenu::Action::play,
            "Earned equipment was not selectable or Back discarded the change");
    session->equip(equipment.new_player());
    windows.human.board = promotion_board;
    require(club.back() == Action::page && club.choose(target(club, "ID_QUIT_CHAMPIONSHIP")) == Action::quit,
            "The imported club could not request to quit");

    session.reset();
    chooser.reload();
    prompted = false;
    answer.start(0);
    auto resumed = chooser.open(nullptr);
    answer.stop();
    require(!prompted && resumed && resumed->player().career == windows && resumed->player().unlocks == earned,
            "Reopening the native copy lost the equipped board or reverted to the original progress");

    // The corrupt row is not playable, but the indexed player with no file
    // is the next row and can start from the original default equipment.
    require(chooser.select_row(first_row) &&
            chooser.navigate(first_row, 0, 1) == first_row + 1 &&
            chooser.navigate(first_row + 1, 0, 1) == first_row + 2 &&
            chooser.focus_bounds(remove).isEmpty(), "An index-only player is not reachable as a read-only original");
    const auto waiting_slot = chooser.selected_path();
    const auto existing_profiles = profiles.folders();
    const auto cursor_before = roster_cursor.next_board;
    prompted = false;
    save_during_confirmation = true;
    answer.start(0);
    require(!chooser.open(nullptr) && prompted && chooser.selected_path() == waiting_slot &&
            chooser.warning().contains("changed") && profiles.folders() == existing_profiles &&
            roster_cursor.next_board == cursor_before,
            "A late Windows save was replaced by a new native season or changed the active row");
    save_during_confirmation = false;
    reply = QMessageBox::Cancel;
    answer.start(0);
    require(!chooser.open(nullptr) && question_text.contains("Import a native copy of Waiting") &&
            contents(late_save) == saved_slot,
            "A slot that appeared after startup did not become an importable save on reload");

    fs::remove(late_save);
    fs::create_symlink(slot.filename(), missing);
    chooser.reload();
    require(chooser.selected_path() != waiting_slot && std::ranges::contains(chooser.names(), std::string_view{"Waiting"}),
            "A linked numbered save was offered as a vanished slot or released its name");
    fs::remove(missing);
    ProfileMenu fresh_slot(indexed, fixture, font, sprites, strings, Discipline::Downhill, waiting_slot, &roster_cursor);
    prompted = false;
    reply = QMessageBox::Yes;
    answer.start(0);
    auto started = fresh_slot.open(nullptr);
    auto starting_unlocks = earned;
    starting_unlocks.levels[0] = true;
    require(prompted && started && started->player().career.human == CareerPlayer{"Waiting", "Akiko", "Board_1"} &&
            started->player().career.completed == std::array<std::uint32_t, 4>{} &&
            started->player().career.opponents.size() == profile.career.opponents.size() &&
            profiles.read(fresh_slot.selected_path()).unlocks == starting_unlocks,
            "Could not save the index-only player's season and active downhill level");

    ProfileMenu second_slot(indexed, fixture, font, sprites, strings, Discipline::Downhill, duplicate_path, &roster_cursor);
    const auto cursor_after_start = roster_cursor.next_board;
    prompted = false;
    answer.start(0);
    auto second_import = second_slot.open(nullptr);
    other_windows.human.name = "Probe";
    require(prompted && second_import && second_import->player().career == other_windows &&
            roster_cursor.next_board == cursor_after_start,
            "Importing a same-named Windows player opened the first slot or advanced the generated roster");
    fresh_slot.create({"Fresh", "data/characters/akiko/plrcnf.txt", "data/boards/board_1/boardcnf.txt", false});
    const auto fresh = profiles.read(fresh_slot.selected_path());
    const auto& previous_roster = started->player().career.opponents;
    const auto board_count = read_settings(indexed.require("data/boards/board_types.txt")).size();
    require(cursor_after_start == previous_roster.size() % board_count &&
            fresh.career.opponents.front().board == previous_roster.at(cursor_after_start).board &&
            fresh.unlocks->levels == starting_unlocks.levels,
            "Creating a second career restarted the generated board rotation or saved the starting level as locked");
    require(contents(slot) == saved_slot && contents(index) == saved_index && contents(mask) == saved_mask &&
            contents(saved_board_file) == saved_boards && contents(saved_level_file) == saved_levels &&
            contents(corrupt) == "unreadable slot" && contents(duplicate) == saved_duplicate && !fs::exists(missing),
            "Native club flow modified the Windows files");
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

void check_shared_loadout(const Installation& game, const fs::path& root,
                          MenuFont& font, MenuSprites& sprites, const MenuStrings& strings) {
    constexpr auto create = "ID_CREATE_PLAYER_SEQUENCE";
    constexpr auto practice = "ID_PRACTISE_MENU_SEQUENCE";
    constexpr auto attack = "ID_ARCADE_TIME_ATTACK_SEQUENCE";
    constexpr auto arcade = "ID_ARCADE_RACE_SEQUENCE";
    constexpr auto akiko = "data/characters/akiko/plrcnf.txt";
    constexpr auto keith = "data/characters/keith/plrcnf.txt";
    constexpr auto vincent = "data/characters/vincent/plrcnf.txt";
    constexpr auto first_board = "data/boards/board_1/boardcnf.txt";
    constexpr auto regular = "ID_STANCE_SELECTION_REGULAR";
    constexpr auto goofy = "ID_STANCE_SELECTION_GOOFY";
    QSettings prefs("boarderzone-native", "viewer");
    prefs.setValue("originalMenu/character", "Akiko");
    prefs.setValue("originalMenu/board", first_board);
    prefs.setValue("originalMenu/goofy", false);

    using Step = RaceMenu::Action;
    const auto choose = [](RaceMenu& menu, std::string_view id) { return menu.choose(target(menu, id)); };
    const auto forward = [&](RaceMenu& menu) { return choose(menu, "ID_OK"); };
    const auto launches_with = [](const RaceMenu& menu, const NewPlayer& equipment) {
        const auto args = menu.arguments();
        const auto rider = args.indexOf("--rider");
        return rider >= 0 && args.value(rider + 1) == QString::fromStdString(equipment.character) &&
               args.value(rider + 2) == QString::fromStdString(equipment.board) &&
               args.contains("--goofy") == equipment.goofy;
    };

    RaceMenu abandoned(game, root, font, sprites, strings, create, true);
    require(abandoned.new_player().character == akiko && forward(abandoned) == Step::page,
            "Create did not inherit the last solo rider or reach the board selector");
    choose(abandoned, "Board_Next");
    choose(abandoned, goofy);
    require(abandoned.back() == Step::page, "Create did not go back to the rider selector");
    choose(abandoned, "Character_Next");
    const auto selected = abandoned.new_player();
    require(selected.character == keith && selected.board != first_board && selected.goofy &&
            abandoned.back() == Step::back, "Could not change and abandon the shared equipment");

    RaceMenu time_trial(game, root, font, sprites, strings, attack, true);
    require(forward(time_trial) == Step::page && forward(time_trial) == Step::page &&
            forward(time_trial) == Step::page && forward(time_trial) == Step::play &&
            launches_with(time_trial, selected),
            "Discarding a draft reset the rider, board or stance of the next Time Attack");

    RaceMenu training(game, root, font, sprites, strings, practice, true);
    require(forward(training) == Step::page, "Could not reach Practice equipment");
    const auto inherited = training.new_player();
    require(inherited.character == selected.character && inherited.board == selected.board && inherited.goofy,
            "Practice did not inherit the Time Attack loadout");
    choose(training, regular);
    require(training.back() == Step::page && training.back() == Step::back,
            "Could not leave Practice after changing stance");

    RaceMenu finished(game, root, font, sprites, strings, create, true);
    choose(finished, "Character_Next");
    require(forward(finished) == Step::page, "Could not reach Create equipment again");
    choose(finished, "Board_Prev");
    require(forward(finished) == Step::play, "Could not complete Create");
    const auto adopted = finished.new_player();
    require(adopted.character == vincent && adopted.board == first_board && !adopted.goofy,
            "Completing Create lost an equipment change or the stance from Practice");

    RaceMenu race(game, root, font, sprites, strings, arcade, true);
    require(forward(race) == Step::page && forward(race) == Step::page && forward(race) == Step::play &&
            launches_with(race, adopted), "Arcade ignored the loadout selected in a completed Create");
}

void check_unavailable_equipment(const Installation& game, MenuFont& font, MenuSprites& sprites,
                                 const MenuStrings& strings, Championship profile) {
    constexpr auto first = "data/boards/board_1/boardcnf.txt";
    constexpr auto fitted = "data/boards/board_2/boardcnf.txt";
    constexpr auto last = "data/boards/board_3/boardcnf.txt";
    profile.career.human.board = "Board_2";
    profile.unlocks->boards = {{"Board_1", true}, {"Board_2", false}, {"Board_3", true}};
    {
        RaceMenu unchanged(game, font, sprites, strings, profile, Discipline::Downhill);
        require(unchanged.choose(target(unchanged, "ID_BACK")) == RaceMenu::Action::play &&
                unchanged.new_player().board == fitted, "Confirming equipment replaced a locked fitted board");
    }
    {
        RaceMenu forward(game, font, sprites, strings, profile, Discipline::Downhill);
        forward.choose(target(forward, "Board_Next"));
        require(forward.new_player().board == last, "Next did not select the next enabled board");
        forward.choose(target(forward, "Board_Prev"));
        require(forward.back() == RaceMenu::Action::play && forward.new_player().board == first,
                "Previous selected a locked board or leaving discarded the explicit change");
    }
    profile.unlocks->boards = {{"Board_1", true}};
    {
        RaceMenu unchanged(game, font, sprites, strings, profile, Discipline::Halfpipe);
        require(unchanged.back() == RaceMenu::Action::play && unchanged.new_player().board == fitted,
                "Leaving Equipment replaced a fitted board that was missing from availability");
    }
    RaceMenu unlisted(game, font, sprites, strings, profile, Discipline::Halfpipe);
    unlisted.choose(target(unlisted, "Board_Prev"));
    require(unlisted.back() == RaceMenu::Action::play && unlisted.new_player().board == first,
            "An explicit choice did not fit the sole available board");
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

void check_disk_confirmation(const Installation& game, const fs::path& root, const fs::path& folder) {
    const PlayerProfiles profiles(game, root);
    auto player = new_championship(game, root, 26, "Disk Operations", "data/characters/akiko/plrcnf.txt",
                                   "data/boards/board_1/boardcnf.txt");
    save_championship(folder, player);
    require(profiles.remember(folder), "Could not list the Disk Operations test player");
    QSettings settings("boarderzone-native", "viewer");
    settings.setValue("openingMovie", 2);
    settings.setValue("reduceMenuMotion", true);
    settings.setValue("sound/music", 0);
    settings.setValue("sound/effects", 0);
    settings.sync();

    std::exception_ptr failure;
    QTimer::singleShot(0, qApp, [&] {
        auto* menu = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        try {
            require(menu != nullptr, "The career menu did not open");
            menu->resize(1024, 768);
            const auto strings = menu_captions(game);
            const auto home = menu_page(game, strings, "ID_MAIN_MENU");
            const auto exhibition = menu_page(game, strings, "ID_OEE_CHOOSE_HALF_PIPE_OR_STADIUM");
            const auto confirm = menu_selection_page(game, strings, "ID_ARE_YOU_SURE_DIALOG");
            MenuSprites sprites;
            const auto center = [&](const auto& mesh, glm::vec2 pos) {
                if (!sprites.contains(mesh)) load_menu_sprites(sprites, game, mesh);
                return sprites.at(mesh).bounds({pos.x, pos.y}).center();
            };
            const auto click = [&](QPointF pos) {
                QMouseEvent press(QEvent::MouseButtonPress, pos, menu->mapToGlobal(pos),
                                  Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
                QMouseEvent release(QEvent::MouseButtonRelease, pos, menu->mapToGlobal(pos),
                                    Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
                QApplication::sendEvent(menu, &press);
                QApplication::sendEvent(menu, &release);
            };
            const auto click_page = [&](const MenuPage& page, std::string_view action) {
                const auto button = std::ranges::find(page.buttons, action, &MenuButton::action);
                require(button != page.buttons.end(), "Missing career entry button");
                click(center(button->mesh, button->position));
            };
            const auto key = [&](int code) {
                QKeyEvent event(QEvent::KeyPress, code, Qt::NoModifier);
                QApplication::sendEvent(menu, &event);
            };
            const auto revision = [&] { return profiles.read(folder).revision; };
            QImage frame(menu->size(), QImage::Format_RGB32);
            const auto heading = [&] {
                menu->render(&frame);
                return frame.copy(QRect(140, 6, 550, 118));
            };
            const auto main_heading = heading();
            const auto& no = confirm.controls.at(1);
            for (const auto* discipline : {"ID_CHAMPIONSHIP_SEQUENCE", "ID_OEE_HALF_PIPE", "ID_OEE_STADIUM_RAMP"}) {
                const bool downhill = std::string_view(discipline) == "ID_CHAMPIONSHIP_SEQUENCE";
                click_page(home, downhill ? discipline : "ID_OEE_SEQUENCE");
                if (!downhill) click_page(exhibition, discipline);
                const auto chooser_heading = heading();
                key(Qt::Key_Return);
                const auto club_heading = heading();
                require(club_heading != chooser_heading && club_heading != main_heading, "Could not reach the numbered club");
                key(Qt::Key_Escape);

                const auto disk = menu_selection_page(game, strings, downhill ? "ID_CHAMPIONSHIP_DISK_OP" : "ID_OEE_DISK_OP");
                const auto disk_heading = heading();
                require(disk_heading != club_heading, "Escape did not open club Disk Operations");
                const auto click_disk = [&](std::string_view id) {
                    const auto button = std::ranges::find(disk.controls, id, &MenuSelectionControl::id);
                    require(button != disk.controls.end(), "Missing Disk Operations button");
                    click(center(button->mesh, button->position));
                };

                const auto before = revision();
                click_disk("ID_SAVE");
                key(Qt::Key_Backspace);
                require(revision() == before && heading() == disk_heading,
                        "Backspace accepted Save or left Disk Operations");
                click_disk("ID_SAVE");
                key(Qt::Key_Return);
                require(revision() == before + 1 && heading() == disk_heading,
                        "Save did not focus Yes, publish exactly once and stay on Disk Operations");

                click_disk("ID_LOAD");
                click(center(no.mesh, confirm.position + no.position));
                require(heading() == disk_heading, "Load No left Disk Operations");
                click_disk("ID_LOAD");
                key(Qt::Key_Return);
                require(heading() == chooser_heading, "Load Yes did not reopen the current series' player chooser");
                key(Qt::Key_Return);
                key(Qt::Key_Escape);

                const auto quit = downhill ? "ID_QUIT_CHAMPIONSHIP" : "ID_QUIT_OEE";
                click_disk(quit);
                key(Qt::Key_Escape);
                require(heading() == disk_heading, "Declining Quit left Disk Operations");
                click_disk("ID_CONTINUE");
                require(heading() == club_heading, "Continue did not return to the numbered club");
                key(Qt::Key_Escape);
                click_disk(quit);
                key(Qt::Key_Return);
                require(heading() == main_heading && revision() == before + 1,
                        "Confirming Quit did not return to the main menu without saving");
            }
        } catch (...) {
            failure = std::current_exception();
        }
        if (menu) menu->done(0);
        else QApplication::exit(1);
    });
    auto ride = +[](const Installation&, NetworkSession&, const QScreen*) -> nlohmann::json {
        throw std::logic_error("Unexpected network race from Disk Operations");
    };
    auto race = +[](const QStringList&) -> nlohmann::json {
        throw std::logic_error("Unexpected club event from Disk Operations");
    };
    show_original_menu(root, {}, {}, *ride, *race);
    if (failure) std::rethrow_exception(failure);
    require(profiles.forget(folder), "Could not unlist the Disk Operations test player");
}

void check_practice_equipment(const Installation& game, const fs::path& root, const PlayerProfiles& profiles,
                              const fs::path& directory, MenuFont& font, MenuSprites& sprites, const MenuStrings& strings) {
    auto session = new_championship(game, root, 26, "Practice", "data/characters/akiko/plrcnf.txt",
                                    "data/boards/board_1/boardcnf.txt");
    session.fixed_clock = 0x12345678;
    save_championship(directory, session);
    ClubSession club(game, root, profiles, directory, Discipline::Downhill);
    const auto* screen = QApplication::primaryScreen();
    const bool goofy = club.arguments("practice", screen).contains("--goofy");
    session.enter_series(Discipline::Downhill);
    const auto clock = session.load_clock();
    session.draw_lighting(Championship::LightingDraw::Downhill);
    const auto character = career_character(session.career.human);
    const auto original = career_board(session.career.human);
    std::uint32_t placement;
    unsigned heartbeat;
    CameraVelocityHistory observer;
    {
        std::optional<SnowField> snow;
        LiveRide ride(game, session.course(), character, original, session.lighting, false, RaceDistance::Full,
                      goofy, RideLoad{clock, &snow, true});
        JudgedRide practice(game, ride, session.course(), character, std::move(snow), 0);
        // During countdown the velocity ring is still empty. Ride beyond
        // release to exercise both a populated history and nonzero phase.
        for (unsigned tick = 0; tick < 521; ++tick) practice.step({.forward = true});
        placement = ride.placement_seed();
        heartbeat = practice.sound_phase();
        observer = practice.observer_history();
        session.seed = practice.random_state();
        auto stage = std::make_unique<ClubStage>(ride, practice);
        save_championship(directory, session);
        club.handoff().published(game, directory, session, std::move(stage));
    }
    club.refresh();
    require(club.player().revision == session.revision && club.player().seed == session.seed &&
                !club.player().qualifier && heartbeat != 0 && !observer.samples.empty(),
            "Leaving Practice did not publish a fresh unqualified ride with live observer state");

    RaceMenu equipment(game, font, sprites, strings, club.player(), Discipline::Downhill);
    equipment.choose(target(equipment, "Board_Next"));
    equipment.choose(target(equipment, goofy ? "ID_STANCE_SELECTION_REGULAR" : "ID_STANCE_SELECTION_GOOFY"));
    require(equipment.back() == RaceMenu::Action::play, "Could not confirm the new Practice equipment");
    const auto selection = equipment.new_player();
    require(selection.board != original && selection.goofy != goofy, "Expected another available board and stance");
    club.equip(selection);
    require(club.player().revision == session.revision + 1 && club.player().seed == session.seed &&
                club.player().lighting == session.lighting && career_board(club.player().career.human) == selection.board,
            "Fitting a board lost the published Practice draw or equipment");
    club.save();
    club.refresh();
    require(club.player().revision == session.revision + 2 && club.player().seed == session.seed,
            "Saving from the Club changed the Practice draw");
    club.skip_qualification();
    const auto grid = profiles.read(directory);
    const bool race_goofy = club.arguments("race", screen).contains("--goofy");
    auto retained = club.handoff().consume(game, directory, grid);
    require(retained && grid.revision == session.revision + 3 && grid.qualifier == Qualifier::Skip &&
                grid.cold_race && !grid.qualifying_placement && race_goofy == selection.goofy &&
                career_board(grid.career.human) == selection.board,
            "Changing equipment discarded Practice or published the wrong Skip launch");

    RideLoad load;
    load.retained = retained->track;
    LiveRide human(game, grid.course(), career_character(grid.career.human), career_board(grid.career.human),
                   grid.lighting, false, RaceDistance::Full, race_goofy, load);
    const ChampionshipMusic music{music_playlist(game, PlaylistUse::race), grid.seed};
    RaceField field(game, grid, human, retained->draw(music.route_seed()), &retained->snow);
    field.paint_launch_snow(retained->forward);
    require(human.placement_seed() == placement && field.sound_phase() == heartbeat && field.draw().observer == observer &&
                field.human_lane() + 1 == field.size() && human.frame().reversed == selection.goofy &&
                career_board(field.player(field.human_lane())) == selection.board,
            "Skip did not combine the Practice scene and heartbeat with the newly equipped last-slot rider");
    field.step({}, false);
    require(human.frame().tick == 1 && !club.handoff().consume(game, directory, grid),
            "The equipped race did not start fresh or left Practice available for a retry");
}

void check_installation(const fs::path& root, const fs::path& folder) {
    const Installation game(root);
    check_disk_confirmation(game, root, folder.parent_path() / "DiskOperations");
    check_vue_background(game);
    MenuSprites sprites;
    MenuFont font(game, {});
    const auto strings = menu_captions(game);
    check_captions(game, font, strings);
    check_track_captions(game, root, folder.parent_path() / "TrackCaptions", strings);
    check_hall_heading(game, folder.parent_path() / "ResultsHall", font, sprites, strings);
    check_club_table_tones(font);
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
    check_unavailable_equipment(game, font, sprites, strings, profile);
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
        const auto* screen = QApplication::primaryScreen();
        const auto practice = session.arguments("practice", screen);
        const auto event = session.arguments(discipline == Discipline::Downhill ? "race" : "event", screen);
        const auto pipe = discipline == Discipline::Halfpipe;
        require(practice.contains("--goofy") && !practice.contains("--record-book") && event.contains("--record-book") &&
                practice.at(2) == (discipline == Discipline::Downhill ? "practice" : pipe ? "pipe-practice" : "air-practice") &&
                event.at(2) == (discipline == Discipline::Downhill ? "race" : pipe ? "pipe-event" : "air-event"),
                "Wrong launch discipline, stance or record book");
    }
    ClubSession current(game, root, profiles, folder, Discipline::Downhill);
    ClubSession stale(game, root, profiles, folder, Discipline::Downhill);
    auto warm = current.player();
    current.skip_qualification();
    reject([&] { stale.save(); });
    reject([&] { ClubSession(game, root, profiles, folder, Discipline::BigAir); });
    stale.refresh();
    const auto& direct = stale.player();
    require(current.player().cold_race && direct.cold_race && direct.qualifier == Qualifier::Skip &&
            !direct.qualifying_placement && direct.grid.order.back() == direct.career.opponents.size() &&
            direct.seed == warm.seed && direct.lighting == warm.lighting,
            "Direct Skip did not preserve a cold sixth-slot grid without a lighting draw");

    const auto warm_folder = folder.parent_path() / "InRideSkip";
    warm.revision = 0;
    save_championship(warm_folder, warm);
    ClubSession in_ride(game, root, profiles, warm_folder, Discipline::Downhill);
    warm.draw_lighting(Championship::LightingDraw::Qualification);
    const auto seed = warm.seed;
    warm.qualify_for_race(game, Qualifier::Skip, {});
    warm.qualifying_placement = 0;
    save_championship(warm_folder, warm);
    auto [qualified, handoff] = resume_club(game, font, sprites, strings, in_ride, "ID_IN_GAME_SKIP_QUALIFICATION");
    require(handoff == ClubResume::Target::race && qualified && in_ride.player().qualifier == Qualifier::Skip &&
            !in_ride.player().cold_race && in_ride.player().qualifying_placement == 0 &&
            in_ride.player().grid.order.back() == warm.career.opponents.size() &&
            in_ride.player().seed == seed && in_ride.player().lighting == warm.lighting,
            "Skipping in a Time ride did not transfer the warm last-slot grid and placement");
    require(qualified->focus_bounds(control(*qualified, "ID_CHAMPIONSHIP_EQUIPMENT")).isEmpty() &&
            qualified->choose(target(*qualified, "ID_CHAMPIONSHIP_PRACTISE_SEQUENCE")) == Action::practice,
            "A qualified rider should be able to practise but not change boards");
    auto [after_practice, destination] = resume_club(game, font, sprites, strings, in_ride, "ID_IN_GAME_QUIT_GAME");
    require(destination == ClubResume::Target::club && after_practice &&
            after_practice->choose(target(*after_practice, "ID_CHAMPIONSHIP_RACE_SEQUENCE")) == Action::race,
            "Leaving practice lost the qualifying grid or launched the race");
    check_next_exhibition_return(game, root, profiles, folder.parent_path() / "NextExhibitionReturn", font, sprites, strings);
    check_next_exhibition_after_transfer(root, folder.parent_path() / "TransferredExhibition", strings, font, sprites);
    check_next_race_return(game, root, profiles, folder.parent_path() / "NextRaceReturn", font, sprites, strings);
    check_downhill_ride_quit(game, root, profiles, folder.parent_path() / "DownhillQuit", font, sprites, strings);
    check_downhill_standings_reentry(game, root, profiles, folder.parent_path() / "DownhillReentry", font, sprites, strings);
    check_practice_equipment(game, root, profiles, folder.parent_path() / "PracticeEquipment", font, sprites, strings);
    check_shared_loadout(game, root, font, sprites, strings);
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
