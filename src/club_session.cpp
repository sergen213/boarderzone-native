#include "club_session.hpp"
#include "club_event.hpp"
#include "menu_progress.hpp"
#include "race_menu.hpp"
#include "roster_items.hpp"
#include <QSettings>
#include <stdexcept>

namespace boarder {
ClubSession::ClubSession(const Installation& game, const fs::path& root, const PlayerProfiles& profiles,
                         fs::path folder, Discipline discipline)
    : game_(game), root_(root), profiles_(profiles), folder_(std::move(folder)), discipline_(discipline),
      goofy_(QSettings("boarderzone-native", "viewer").value("originalMenu/goofy", read_course_defaults(game).goofy).toBool()) {
    refresh();
    if (discipline_ == Discipline::Downhill &&
        !player_.standings.disciplines[static_cast<std::size_t>(Discipline::Downhill)].empty()) {
        standings_reset_revision_ = player_.revision;
        player_.reopen_downhill_standings();
    }
    if (!profiles_.remember(folder_)) throw std::runtime_error("Cannot update the player list");
}

void ClubSession::refresh() {
    auto player = profiles_.read(folder_);
    if (discipline_ != Discipline::Downhill && player.qualifier)
        throw std::runtime_error("Finish your qualified downhill race before entering an Exhibition.");
    player.recover_unlocks(game_);
    menu_promotions(root_).apply(*player.unlocks);
    if (discipline_ == Discipline::Downhill) player.enable_current_level();
    // A ride that did not publish must not restore the old table on return.
    if (standings_reset_revision_ == player.revision) player.reopen_downhill_standings();
    else standings_reset_revision_.reset();
    player_ = std::move(player);
}

void ClubSession::save() {
    const auto previous = player_.revision;
    save_championship(championship_profile_path(root_, folder_), player_);
    handoff_.saved(previous, player_);
}

void ClubSession::equip(const NewPlayer& selection) {
    if (selection.board != career_board(player_.career.human)) {
        auto next = player_;
        next.equip(game_, roster_item_id(selection.board));
        save_championship(championship_profile_path(root_, folder_), next);
        handoff_.saved(player_.revision, next);
        player_ = std::move(next);
    }
    goofy_ = selection.goofy;
    QSettings("boarderzone-native", "viewer").setValue("originalMenu/goofy", goofy_);
}

void ClubSession::skip_qualification() {
    // Skip has no ride or lighting draw. Only adopt the grid after publication.
    auto next = player_;
    next.skip_qualification(game_);
    save_championship(championship_profile_path(root_, folder_), next);
    handoff_.skipped(player_, next);
    player_ = std::move(next);
}

RaceLoading ClubSession::loading(const MenuStrings& strings, std::string_view action) const {
    const bool practice = action == "practice";
    if (discipline_ != Discipline::Downhill) {
        if (!practice && action != "event") throw std::runtime_error("Unknown Exhibition ride");
        return race_loading(strings, event_course(player_.career, discipline_),
                            practice ? "TEXT_ID_PRACTISE" : "TEXT_ID_EVENT");
    }
    if (practice || action == "race")
        return race_loading(strings, player_.course(), practice ? "TEXT_ID_PRACTISE" : "TEXT_ID_RACE");

    // Both hosts set the title at 41e249 before dispatching the three qualifying modes.
    const auto type = parse_qualifier(action);
    if (type == Qualifier::Skip) throw std::runtime_error("Skipping qualification has no ride");
    auto course = player_.course();
    if (type != Qualifier::Time) course = qualifier_course(course, type);
    return race_loading(strings, std::move(course), "TEXT_ID_QUALIFICATION");
}

QStringList ClubSession::arguments(QString action, const QScreen* screen) const {
    if (discipline_ != Discipline::Downhill) {
        const auto prefix = discipline_ == Discipline::BigAir ? "air-" : "pipe-";
        action.prepend(prefix);
    }
    auto arguments = club_event_arguments(folder_, std::move(action), goofy_, screen);
    if (standings_reset_revision_ == player_.revision)
        arguments << "--reopen-downhill-standings" << QString::number(player_.revision);
    return arguments;
}
} // namespace boarder
