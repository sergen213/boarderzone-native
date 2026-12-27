#include "club_menu.hpp"
#include "club_session.hpp"
#include "profile_menu.hpp"
#include "race_menu.hpp"
#include <QApplication>
#include <QKeyEvent>
#include <QSettings>
#include <QTemporaryDir>
#include <algorithm>
#include <array>
#include <iostream>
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

void check_installation(const fs::path& root, const fs::path& folder) {
    const Installation game(root);
    MenuSprites sprites;
    MenuFont font(game, {});
    const auto strings = menu_strings(game);
    const PlayerProfiles profiles(game, root);
    auto profile = new_championship(game, root, 26, "Probe", "data/characters/akiko/plrcnf.txt",
                                    "data/boards/board_1/boardcnf.txt");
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
}
} // namespace

int main(int argc, char** argv) try {
    QApplication app(argc, argv);
    QTemporaryDir temporary;
    if (!temporary.isValid() || argc != 2) return 1;
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, temporary.path());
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
