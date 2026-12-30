#pragma once
#include "menu_data.hpp"
#include "player_profiles.hpp"
#include "club_stage.hpp"

class QScreen;

namespace boarder {
struct NewPlayer;

// An open club always refers to the displayed generation. On return from
// a child process, read its published snapshot before offering another ride.
class ClubSession {
public:
    ClubSession(const Installation& game, const fs::path& root, const PlayerProfiles& profiles,
                fs::path folder, Discipline discipline);
    const Championship& player() const { return player_; }
    Discipline discipline() const { return discipline_; }
    ClubHandoff& handoff() { return handoff_; }
    void refresh();
    void equip(const NewPlayer& selection);
    void skip_qualification();
    void save();
    RaceLoading loading(const MenuStrings& strings, std::string_view action) const;
    QStringList arguments(QString action, const QScreen* screen) const;
private:
    const Installation& game_;
    const fs::path& root_;
    const PlayerProfiles& profiles_;
    fs::path folder_;
    Discipline discipline_;
    bool goofy_;
    Championship player_;
    ClubHandoff handoff_;
    std::optional<unsigned> standings_reset_revision_;
};
} // namespace boarder
