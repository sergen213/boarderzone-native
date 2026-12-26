#include "player_info.hpp"
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;

void selected_player(const MenuStrings& strings) {
    Championship profile;
    auto& career = profile.career;
    career.human.name = "Zoë";
    career.human.standings = {ClubStanding{14, 2}, ClubStanding{10, 3}, ClubStanding{2, 1}};
    career.completed = {0, 53, 2, 1};
    const auto check = [&](Discipline discipline, const std::string& track, const char* club, const char* points) {
        const bool downhill = discipline == Discipline::Downhill;
        const std::string prefix = downhill ? "TEXT_ID_CHAMPIONSHIP_PLAYER_INFO_" : "TEXT_ID_OEE_PLAYER_INFO_";
        const auto values = player_info(strings, profile, discipline);
        if (values.at(prefix + "NAME") != "Zo\xeb" ||
            values.at(prefix + "CLUB") != strings.at("TEXT_ID_CLUB") + " : " + strings.at(club) ||
            values.at(prefix + (downhill ? "CHAMPIONSHIP_POINTS" : "OEE_POINTS")) !=
                strings.at("TEXT_ID_POINTS") + " : " + points ||
            values.at(prefix + "TRACK_NAME") != strings.at("TEXT_ID_TRACK") + " : " + track)
            throw std::logic_error("Incorrect selected player, standing or next venue on " + prefix);
    };
    check(Discipline::Downhill, strings.at("TEXT_ID_Alpine_Tracks_Medium"), "TEXT_ID_CLUB_2", "14");
    check(Discipline::BigAir, strings.at("TEXT_ID_Village_Ramp_Easy") + " (3 / 3)", "TEXT_ID_CLUB_3", "10");
    check(Discipline::Halfpipe, strings.at("TEXT_ID_Alpine_Halfpipe_Easy") + " (2 / 3)", "TEXT_ID_CLUB_1", "2");
    career.completed[0] = 1;
    check(Discipline::Downhill, strings.at("TEXT_ID_Forest_Tracks_Medium"), "TEXT_ID_CLUB_2", "14");
}
} // namespace

int main(int argc, char** argv) try {
    selected_player({{"TEXT_ID_CLUB", "Team"}, {"TEXT_ID_POINTS", "Punkte"},
        {"TEXT_ID_TRACK", "Piste"}, {"TEXT_ID_CLUB_1", "Eins"}, {"TEXT_ID_CLUB_2", "Zwei"},
        {"TEXT_ID_CLUB_3", "Drei"}, {"TEXT_ID_Alpine_Tracks_Medium", "Eis"},
        {"TEXT_ID_Forest_Tracks_Medium", "Flu\xdf"},
        {"TEXT_ID_Village_Ramp_Easy", "Sprung"}, {"TEXT_ID_Alpine_Halfpipe_Easy", "Rohr"}});
    for (int i = 1; i < argc; ++i) {
        const Installation game(argv[i]);
        selected_player(menu_strings(game));
    }
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
