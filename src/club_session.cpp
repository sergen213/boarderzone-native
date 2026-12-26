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
    if (!profiles_.remember(folder_)) throw std::runtime_error("Cannot update the player list");
}

void ClubSession::refresh() {
    auto player = profiles_.read(folder_);
    if (discipline_ != Discipline::Downhill && player.qualifier)
        throw std::runtime_error("Finish your qualified downhill race before entering an Exhibition.");
    player.recover_unlocks(game_);
    apply_promotions(*player.unlocks, root_);
    player_ = std::move(player);
}

void ClubSession::save() {
    save_championship(championship_profile_path(root_, folder_), player_);
}

void ClubSession::equip(const NewPlayer& selection) {
    if (selection.board != career_board(player_.career.human)) {
        auto next = player_;
        next.equip(game_, roster_item_id(selection.board));
        save_championship(championship_profile_path(root_, folder_), next);
        player_ = std::move(next);
    }
    goofy_ = selection.goofy;
    QSettings("boarderzone-native", "viewer").setValue("originalMenu/goofy", goofy_);
}

void ClubSession::skip_qualification() {
    // Skip has no ride or lighting draw. Only adopt the grid after publication.
    auto next = player_;
    next.qualify_for_race(game_, Qualifier::Skip, {});
    save_championship(championship_profile_path(root_, folder_), next);
    player_ = std::move(next);
}

QStringList ClubSession::arguments(QString action) const {
    if (discipline_ != Discipline::Downhill) {
        const auto prefix = discipline_ == Discipline::BigAir ? "air-" : "pipe-";
        action.prepend(prefix);
    }
    return club_event_arguments(folder_, std::move(action), goofy_);
}
} // namespace boarder
