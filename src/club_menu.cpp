#include "club_menu.hpp"
#include "club_session.hpp"
#include "menu_keys.hpp"
#include "player_info.hpp"
#include <QSettings>
#include <algorithm>
#include <stdexcept>

namespace boarder {
namespace {
QPointF position(const MenuSelectionControl& c) { return {c.position.x, c.position.y}; }

constexpr auto method_key = "originalMenu/qualificationMode";

std::string preferred_method(const Installation& game) {
    const auto saved = QSettings("boarderzone-native", "viewer").value(method_key);
    if (saved.isValid()) return saved.toString().toStdString();

    // B 449f69 / E 449f59: Half Pipe is registered before Defaults.txt is read.
    std::string id;
    const auto file = game.files().find("saved_data/defaults.txt");
    if (file != game.files().end())
        for (const auto& field : read_settings(file->second))
            if (field.name == "qualification_mode") id = text(field);
    return id;
}
} // namespace

void ClubMenu::Panel::bind(std::string_view id, Action action, Screen target, bool enabled) {
    const auto it = std::ranges::find(layout.controls, id, &MenuSelectionControl::id);
    if (it == layout.controls.end() || it->kind != "Menu_Button")
        throw std::runtime_error("Missing club button: " + std::string(id));
    const int index = int(it - layout.controls.begin());
    choices[index] = {action, target, enabled};
    if (enabled && focus < 0) focus = index;
}

ClubMenu::ClubMenu(const Installation& game, MenuFont& font, MenuSprites& sprites, const MenuStrings& strings,
                   const Championship& profile, Discipline discipline)
    : font_(font), sprites_(sprites) {
    const bool downhill = discipline == Discipline::Downhill;
    const bool qualified = profile.qualifier.has_value();
    const std::string prefix = downhill ? "ID_CHAMPIONSHIP_" : "ID_OEE_";
    const auto offsets = read_settings(game.require("supreme/main_menu/main_menu/menu_text_offsets.txt"));
    const auto offset = vector3(offsets, "button_label_offset");
    label_offset_ = {offset.x, offset.y};
    auto info = player_info(strings, profile, discipline);
    const auto prepare = [&](Screen screen, const std::string& id) -> Panel& {
        auto& panel = panels_[screen];
        auto& layout = panel.layout;
        layout = menu_selection_page(game, strings, id);
        panel.choices.resize(layout.controls.size());
        font.include(layout.title);
        font.include(layout.subtitle);
        for (auto& c : layout.controls) {
            if (c.kind == "Menu_Results_Shower") {
                if (screen != club || ranking_) throw std::runtime_error("Unexpected club table: " + id);
                ranking_.emplace(strings, font, c, profile, discipline);
                ranking_left_ = c.position.x;
            } else if (c.kind == "Text_Shower") {
                if (auto it = info.find(c.id); it != info.end()) c.label = std::move(it->second);
            } else if (c.kind != "Menu_Button") {
                throw std::runtime_error("Unsupported club control: " + c.id);
            }
            if (c.id == "ID_BACK" || c.id == "ID_DUMMY") c.label.clear();
            font.include(c.label);
            if (c.mesh.empty()) continue;
            if (!sprites.contains(c.mesh)) load_menu_sprites(sprites, game, c.mesh);
            if (!sprites.contains(c.mesh) || (c.kind == "Menu_Button" && c.id != "ID_DUMMY" &&
                                              !sprites.contains(c.mesh + "_focus")))
                throw std::runtime_error("Missing club artwork: " + c.mesh);
        }
        return panel;
    };

    // B/E 420370 and 438450 suffix the page with the player's club in this series.
    const int number = profile.career.human.standings.at(std::size_t(discipline)).club;
    auto& main = prepare(club, prefix + "MENU_" + std::to_string(number));
    if (!ranking_) throw std::runtime_error("Missing club ranking");
    const auto race = menu_sequence(game, prefix + "RACE_SEQUENCE");
    const auto practice = menu_sequence(game, prefix + "PRACTISE_SEQUENCE");
    if (practice.size() != 1 || practice.front() != (downhill ? "ID_CHAMPIONSHIP_PRACTISE_RACE" : "ID_OEE_PRACTISE"))
        throw std::runtime_error("Unsupported club practice sequence");
    if (downhill) {
        if (race.size() != 3 || race[0] != "ID_CHAMPIONSHIP_CHOOSE_QUALIFICATION_METHOD" ||
            race[1] != "ID_CHAMPIONSHIP_QUALIFICATION" || race[2] != "ID_CHAMPIONSHIP_RACE")
            throw std::runtime_error("Unsupported Championship race sequence");
        main.bind(prefix + "RACE_SEQUENCE", qualified ? Action::race : Action::page, methods);
        if (!qualified) {
            // B/E 404d00 and 4295db: the four methods are separate actions, not radio buttons.
            auto& chooser = prepare(methods, race.front());
            chooser.bind("ID_QUALIFICATION_METHOD_HALF_PIPE", Action::qualify_pipe);
            chooser.bind("ID_QUALIFICATION_METHOD_STADIUM_RAMP", Action::qualify_air);
            chooser.bind("ID_QUALIFICATION_METHOD_TIME_RACE", Action::qualify_time);
            chooser.bind("ID_QUALIFICATION_SKIP", Action::skip);
            chooser.bind("ID_BACK", Action::page);

            // 404bc0 restores the action ID, not the ride name. Main_Menu 10016bde
            // searches the default buttons for an enabled child to focus.
            const auto& controls = chooser.layout.controls;
            const auto preferred = std::ranges::find(controls, preferred_method(game), &MenuSelectionControl::id);
            if (preferred != controls.end()) {
                const int index = int(preferred - controls.begin());
                if (chooser.choices[index].enabled && chooser.choices[index].action != Action::page)
                    chooser.focus = index;
            }
        }
    } else {
        if (race.size() != 1 || race.front() != "ID_OEE_RACE")
            throw std::runtime_error("Unsupported Exhibition race sequence");
        main.bind(prefix + "RACE_SEQUENCE", Action::compete, club, !qualified);
    }
    main.bind(prefix + "DISK_OP", Action::page, disk);
    main.bind(prefix + "EQUIPMENT", Action::equip, club, !qualified);
    main.bind(prefix + "PRACTISE_SEQUENCE", Action::practice, club, downhill || !qualified);
    auto& files = prepare(disk, prefix + "DISK_OP");
    files.bind("ID_CONTINUE", Action::page);
    files.bind("ID_LOAD", Action::load);
    files.bind("ID_SAVE", Action::save);
    files.bind(downhill ? "ID_QUIT_CHAMPIONSHIP" : "ID_QUIT_OEE", Action::quit);
}

QRectF ClubMenu::focus_bounds(int index) const {
    const auto& panel = panels_[screen_];
    if (index < 0 || index >= int(panel.choices.size()) || !panel.choices[index].enabled) return {};
    const auto& c = panel.layout.controls[index];
    return sprites_.at(c.mesh).bounds(position(c));
}

int ClubMenu::hit(QPointF point) const {
    for (int i = int(page().controls.size()) - 1; i >= 0; --i)
        if (focus_bounds(i).contains(point)) return i;
    return -1;
}

int ClubMenu::navigate(int from, int dx, int dy) const {
    return menu_neighbor(from, dx, dy, int(page().controls.size()), [&](int i) { return focus_bounds(i); });
}

void ClubMenu::draw(QPainter& painter, int focus, double seconds, bool reduce_motion) const {
    const auto& panel = panels_[screen_];
    for (int i = 0; i < int(panel.layout.controls.size()); ++i) {
        const auto& c = panel.layout.controls[i];
        if (c.kind == "Menu_Results_Shower") {
            ranking_->draw(painter, font_, sprites_, c, seconds, reduce_motion);
            continue;
        }
        const bool enabled = panel.choices[i].enabled;
        const bool dim = !enabled && c.kind == "Menu_Button" && c.id != "ID_DUMMY";
        if (dim) {
            painter.save();
            painter.setOpacity(.38);
        }
        const auto pos = position(c);
        if (!c.mesh.empty()) {
            const auto& sprite = enabled && focus == i ? sprites_.at(c.mesh + "_focus") : sprites_.at(c.mesh);
            sprite.draw(painter, pos);
            const auto rect = sprite.bounds(pos);
            if (c.kind == "Text_Shower") {
                const auto start = rect.topLeft() + label_offset_;
                // Long Exhibition captions share their line with the ranking.
                const auto width = start.x() < ranking_left_ && !c.id.ends_with("_RANKING")
                    ? std::min<double>(c.width, ranking_left_ - start.x() - 12) : c.width;
                font_.draw(painter, start, c.label, c.scale, width);
            } else if (!c.label.empty()) {
                font_.draw_button(painter, rect, label_offset_, c.label);
            }
        } else {
            font_.draw(painter, pos, c.label, c.scale, c.width);
        }
        if (dim) painter.restore();
    }
}

ClubMenu::Action ClubMenu::choose(int index) {
    const auto& choices = panels_[screen_].choices;
    if (index < 0 || index >= int(choices.size()) || !choices[index].enabled) return Action::page;
    const auto& choice = choices[index];
    if (choice.action == Action::page) screen_ = choice.target;
    else if (screen_ == methods) {
        panels_[methods].focus = index;
        QSettings("boarderzone-native", "viewer").setValue(method_key, QString::fromStdString(page().controls[index].id));
    }
    return choice.action;
}

ClubMenu::Action ClubMenu::back() {
    // B 449840 / E 449830 put Back or Continue before Championship and OEE
    // Disk Operations. The methods and disk pages have those exits; the club does not.
    screen_ = screen_ == club ? disk : club;
    return Action::page;
}

void ClubMenu::qualification() {
    if (panels_[methods].focus >= 0) screen_ = methods;
}

ClubResume resume_club(const Installation& game, MenuFont& font, MenuSprites& sprites,
                       const MenuStrings& strings, ClubSession& session, const QString& next_action) {
    using Target = ClubResume::Target;
    session.refresh();
    // B/E 405d15 maps EXIT to STOP_SEQUENCE. Both Quit actions unwind
    // the whole series, including after acknowledgement of the last round.
    // Practice returns normally with ID_IN_GAME_QUIT_GAME instead.
    if (next_action == "ID_QUIT_CHAMPIONSHIP" || next_action == "ID_QUIT_OEE")
        return {nullptr, Target::home};

    // B/E 405dab and 40de77 return the parent club page after a race or event.
    // Rebuild from the current profile: the Exhibition ceremony may have moved clubs (43841c).
    auto menu = std::make_unique<ClubMenu>(game, font, sprites, strings, session.player(), session.discipline());
    const bool qualified = next_action == "ID_IN_GAME_QUALIFICATION_RACE" ||
                           next_action == "ID_IN_GAME_SKIP_QUALIFICATION";
    return {std::move(menu), qualified ? Target::race : Target::club};
}
} // namespace boarder
