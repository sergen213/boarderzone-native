#include "player_info.hpp"
#include "legacy_text.hpp"
#include <array>

namespace boarder {
namespace {
// B 447f90 / E 447f80: TEXT_ID_<environment>_<type>_<level>.
std::string track_key(const Career& career, Discipline discipline, int club) {
    constexpr std::array environments{"Alpine", "Forest", "Village"};
    constexpr std::array difficulties{"Easy", "Medium", "Hard"};
    std::string key = "TEXT_ID_";
    if (discipline == Discipline::Downhill) {
        key += environments.at(career.completed[0]);
        key += "_Tracks_";
        key += difficulties.at(club - 1);
    } else {
        // All three events in an exhibition club share the same venue.
        key += environments.at(club - 1);
        key += discipline == Discipline::BigAir ? "_Ramp_Easy" : "_Halfpipe_Easy";
    }
    return key;
}
} // namespace

std::map<std::string, std::string> player_info(const MenuStrings& strings,
                                              const Championship& profile, Discipline discipline) {
    // B/E 430cd0 dispatches the installed controls to B 455e40 / E 455d20
    // (Championship) or B 456cb0 / E 456b90 (One Event Exhibition).
    const auto& career = profile.career;
    const auto& standing = career.human.standings.at(std::size_t(discipline));
    const bool downhill = discipline == Discipline::Downhill;
    const std::string prefix = downhill ? "TEXT_ID_CHAMPIONSHIP_PLAYER_INFO_" : "TEXT_ID_OEE_PLAYER_INFO_";
    std::map<std::string, std::string> values;
    auto& name = values[prefix + "NAME"];
    std::string_view remaining = career.human.name;
    while (!remaining.empty()) name += static_cast<char>(take_latin1_byte(remaining));

    values.emplace(prefix + "CLUB", strings.at("TEXT_ID_CLUB") + " : " +
                   strings.at("TEXT_ID_CLUB_" + std::to_string(standing.club)));
    values.emplace(prefix + (downhill ? "CHAMPIONSHIP_POINTS" : "OEE_POINTS"),
                   strings.at("TEXT_ID_POINTS") + " : " + std::to_string(standing.points));
    auto& track = values[prefix + "TRACK_NAME"];
    track = strings.at("TEXT_ID_TRACK") + " : " + strings.at(track_key(career, discipline, standing.club));
    if (!downhill) {
        // B 457614 / E 4574f4: 4 minus the remaining events, including this one.
        const auto completed = career.completed[discipline == Discipline::BigAir ? 2 : 3];
        track += " (" + std::to_string(completed + 1) + " / 3)";
    }
    return values;
}
} // namespace boarder
