#include "career.hpp"
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace boarder;
void require(bool ok, const char* reason) {
    if (!ok) throw std::runtime_error(reason);
}

Career field(int club, int opponents) {
    Career career;
    career.human.standings[0].club = club;
    for (int i = 0; i < opponents; ++i) {
        auto& player = career.opponents.emplace_back();
        player.standings[0].club = club;
        player.name = std::to_string(i);
    }
    return career;
}

void scores_and_draws() {
    auto career = field(1, 27);
    for (int i = 12; i < 25; ++i) career.opponents[i].standings[0].club = 2;
    for (int i = 25; i < 27; ++i) career.opponents[i].standings[0].club = 3;
    career.human.standings[0].points = 4;
    std::uint32_t seed = 1;
    const std::size_t order[]{3, 27, 1, 0, 4, 2};
    StandingOrder standings;
    const auto result = award_race(career, order, seed, standings);
    require(result.place == 2 && result.points == 6 && result.standing == 1 && !result.ceremony &&
            career.human.standings[0].points == 10 && career.completed[0] == 1,
            "The previous leader stays ahead of both a racing and a simulated rival catching up");
    const int scores[]{2, 4, 0, 10, 1, 0, 4, 2, 6, 1, 10, 0,
                       10, 0, 4, 2, 6, 2, 1, 6, 0, 1, 4, 10, 0, 2, 4};
    for (std::size_t i = 0; i < career.opponents.size(); ++i)
        require(career.opponents[i].standings[0].points == scores[i],
                "Nonparticipants draw from independent club pools in roster order");
    require(seed == 2503793637u, "Empty pools must not consume random draws");
}

void repeated_names() {
    for (auto discipline : {Discipline::Downhill, Discipline::BigAir, Discipline::Halfpipe}) {
        const auto column = std::size_t(discipline);
        auto career = field(1, 8);
        career.human.name = "Human";
        career.opponents[0].name = career.opponents[1].name = career.opponents[6].name = "Nora";
        career.opponents[7].name = "nora";
        for (int i : {5, 6, 7}) career.opponents[i].standings[column].club = 2;
        // One simulated club has two identical names distinct from the starters.
        career.opponents[5].name = "nora";
        std::uint32_t seed = 3;
        StandingOrder standings;
        const auto order = race_grid(career, discipline);
        const auto first = award_race(career, order, seed, standings, discipline);
        require(first.standing == 6 && standings.points(career, column, 0) == 16 &&
                standings.points(career, column, 1) == 0 && career.opponents[0].standings[column].points == 0 &&
                career.opponents[1].standings[column].points == 0,
                "Both prizes go to the first named row but the last row is saved for both starters");
        require(career.opponents[5].standings[column].points == 10 &&
                career.opponents[6].standings[column].points == 0 && seed == 471647893u &&
                career.opponents[7].standings[column].points == 2 && standings.points(career, column, 5) == 2 &&
                standings.points(career, column, 7) == 0,
                "Simulation skips exact starter names across clubs and replaces rather than adds duplicate totals");
        award_race(career, order, seed, standings, discipline);
        const auto third = award_race(career, order, seed, standings, discipline);
        require(third.ceremony && third.ranking.front().points == 48 && third.ranking[4].points == 0 &&
                career.opponents[0].standings[column].club == 2 && career.opponents[1].standings[column].club == 2 &&
                standings == StandingOrder{},
                "Duplicate standings accumulate until the ceremony and transfer at the first matching rank");
    }
}

void ceremony() {
    auto career = field(2, 17);
    for (int i = 5; i < 11; ++i) career.opponents[i].standings[0].club = 1;
    for (int i = 11; i < 17; ++i) career.opponents[i].standings[0].club = 3;
    career.completed = {2, 7, 1, 2};
    career.human.name = "Nora";
    career.opponents[0].name = "Alex";
    career.human.standings[1] = {17, 3};
    career.opponents[5].standings[2] = {8, 2};
    std::uint32_t seed = 1;
    const std::size_t order[]{0, 1, 17, 2, 3, 4};
    StandingOrder standings;
    const auto result = award_race(career, order, seed, standings);
    require(result.ceremony && result.previous_club == 2 && result.standing == 3 &&
            result.place == 3 && result.points == 4, "Ceremony reports standings before promotion");
    require(result.ranking.size() == 6 && result.ranking[0].name == "Alex" && result.ranking[0].points == 10 &&
            result.ranking[2].name == "Nora" && result.ranking[2].points == 4 && result.ranking[5].points == 0,
            "Ceremony must preserve the completed club, not the promoted roster with zero points");
    require(career.human.standings[0] == ClubStanding{0, 3} &&
            career.completed == std::array<std::uint32_t, 4>{0, 7, 1, 2} &&
            career.human.standings[1] == ClubStanding{17, 3} &&
            career.opponents[5].standings[2] == ClubStanding{8, 2},
            "Promotion must reset only the championship round");
    // Simulated lower club: 0,1,1,10,6,2. Upper: 10,0,4,2,6,2.
    const int clubs[]{3, 3, 1, 1, 1, 1, 1, 1, 2, 2, 2, 3, 2, 3, 2, 3, 2};
    for (std::size_t i = 0; i < career.opponents.size(); ++i)
        require(career.opponents[i].standings[0] == ClubStanding{0, clubs[i]},
                "All divisions must advance using the original club sizes and simulated points");
    require(race_grid(career) == std::vector<std::size_t>{0, 1, 11, 13, 15, 17},
            "New grid follows roster order, not the previous standings");
    require(club_ranking(career, Discipline::Downhill, standings) == std::vector<std::size_t>{0, 1, 11, 13, 15, 17},
            "Promotion must rebuild the new club in roster order, including riders from both former clubs");
}

void ceremony_predictions() {
    for (auto discipline : {Discipline::Downhill, Discipline::BigAir, Discipline::Halfpipe}) {
        const auto column = std::size_t(discipline);
        auto career = field(2, 5);
        career.completed = {2, 0, 2, 2};
        career.human.standings[column].club = 2;
        for (auto& rival : career.opponents) rival.standings[column].club = 2;
        StandingOrder standings;
        std::uint32_t seed = 1;
        const auto last = award_race(career, race_grid(career, discipline), seed, standings, discipline);
        require(last.ceremony && last.standing == 6 && ceremony_club(last.previous_club, last.standing) == 2 &&
                career.human.standings[column].club == 1,
                "Sixth of six hears stay even though the short club relegates the rider");

        // The fourth-place rival was relegated too and now starts first.
        // The last finisher shares the winner's name and inherits that rank.
        career.human.name = career.opponents[3].name;
        career.completed = {2, 0, 2, 2};
        const auto tied = award_race(career, race_grid(career, discipline), seed, standings, discipline);
        require(tied.standing == 1 && tied.place > 1 && ceremony_club(tied.previous_club, tied.standing) == 2 &&
                career.human.standings[column].club == 2,
                "The ceremony uses first matching name in the completed club, not finish place");
    }

    auto large = field(2, 12);
    large.completed[0] = 2;
    large.human.standings[0].points = 11;
    for (int i = 0; i < 9; ++i) large.opponents[i].standings[0].points = 20;
    StandingOrder standings;
    std::uint32_t seed = 1;
    const auto tenth = award_race(large, race_grid(large), seed, standings);
    require(tenth.standing == 10 && ceremony_club(tenth.previous_club, tenth.standing) == 1 &&
            large.human.standings[0].club == 2,
            "Tenth of thirteen hears drop even though three riders are below");
    require(ceremony_club(2, 9) == 2 && ceremony_club(2, 4) == 2 && ceremony_club(2, 3) == 3 &&
            ceremony_club(3, 1) == 3 && ceremony_club(1, 12) == 1,
            "Ceremony boundaries respect both the podium and club limits");
}

void independent_series() {
    auto career = field(1, 7);
    career.completed = {2, 7, 2, 1};
    career.human.standings[0].points = 12;
    career.human.standings[1] = {7, 2};
    career.human.standings[2] = {5, 3};
    for (int i : {1, 3, 4, 5, 6}) career.opponents[i].standings[1].club = 2;
    for (int i : {0, 2, 5}) career.opponents[i].standings[2].club = 3;
    const auto before = career;
    std::uint32_t seed = 1;
    require(race_grid(career, Discipline::BigAir) == std::vector<std::size_t>{1, 3, 4, 5, 6, 7} &&
            race_grid(career, Discipline::Halfpipe) == std::vector<std::size_t>{0, 2, 5, 7},
            "Each series selects its own club from the same roster");
    const std::size_t pipe_order[]{5, 0, 7, 2};
    StandingOrder standings;
    const auto pipe = award_race(career, pipe_order, seed, standings, Discipline::Halfpipe);
    require(!pipe.ceremony && pipe.place == 3 && pipe.standing == 2 && pipe.points == 4 &&
            career.completed == std::array<std::uint32_t, 4>{2, 7, 2, 2} &&
            career.human.standings[2] == ClubStanding{9, 3} &&
            career.opponents[5].standings[2].points == 10 && career.opponents[0].standings[2].points == 6,
            "Halfpipe scores must follow finish order, not roster indices");
    const auto after_pipe = career;
    const std::size_t air_order[]{3, 7, 1, 6, 4, 5};
    const auto air = award_race(career, air_order, seed, standings, Discipline::BigAir);
    require(air.ceremony && air.previous_club == 2 && air.place == 2 && air.standing == 1 &&
            career.completed == std::array<std::uint32_t, 4>{2, 7, 0, 2} &&
            career.human.standings[0] == before.human.standings[0] &&
            career.human.standings[1] == ClubStanding{0, 3} &&
            career.human.standings[2] == after_pipe.human.standings[2],
            "Big Air promotion must leave both other series in progress");
    require(air.ranking.size() == 6 && air.ranking.front().points == 13 && air.ranking[1].points == 10,
            "Exhibition ceremony must rank cumulative points from the active discipline");
    require(career.opponents[1].standings[1].club == 3 && career.opponents[6].standings[1].club == 1,
            "Exhibition ceremonies must promote and relegate the selected club's opponents");
    for (std::size_t i = 0; i < career.opponents.size(); ++i)
        require(career.opponents[i].standings[0] == before.opponents[i].standings[0] &&
                career.opponents[i].standings[1].points == 0 &&
                career.opponents[i].standings[2] == after_pipe.opponents[i].standings[2],
                "Simulated and racing opponents must reset only their Big Air points");
}

void podium_tie() {
    auto career = field(2, 6);
    career.completed[0] = 2;
    career.opponents[2].standings[0].points = 2;
    const std::size_t order[]{0, 1, 6, 2, 3, 4};
    std::uint32_t seed = 1;
    StandingOrder standings;
    const auto result = award_race(career, order, seed, standings);
    require(result.standing == 4 && career.human.standings[0].club == 2 &&
            career.opponents[2].standings[0].club == 3,
            "A tie for third promotes the rider who entered the race ahead");
}

void consecutive_ties() {
    auto career = field(2, 6);
    career.human.name = "Nora";
    // The other heat gives rival 5 zero, ten, then zero points.
    std::uint32_t seed = 91;
    StandingOrder standings;
    const std::size_t win[]{6, 0, 1, 2, 3, 4};
    const auto last = race_grid(career);
    award_race(career, win, seed, standings);
    const auto second = award_race(career, last, seed, standings);
    require(second.standing == 2 &&
            club_ranking(career, Discipline::Downhill, standings) == std::vector<std::size_t>{0, 6, 1, 5, 2, 3, 4},
            "A tied starter keeps the lead over a simulated rival even when that rival comes first in the roster");
    require(club_ranking(career, Discipline::Downhill, {}) == std::vector<std::size_t>{0, 1, 5, 6, 2, 3, 4},
            "Rebuilding from a career without a live table must use roster order on equal points");
    const auto third = award_race(career, last, seed, standings);
    require(third.standing == 3 && third.ranking.size() == 7 && third.ranking[2].name == "Nora" &&
            third.ranking[3].name == "5" && third.ranking[4].name == "2" &&
            career.human.standings[0].club == 3 && career.opponents[5].standings[0].club == 2 &&
            career.opponents[2].standings[0].club == 1,
            "A three-way tie across promotion and demotion must preserve the previous heat's tie order");
}

void simulated_promotion() {
    auto career = field(2, 11);
    career.completed[0] = 2;
    // The simulated club draws 0,1,1,10,6,2. Riders 8 and 9 tie for third.
    const int points[]{11, 10, 0, 0, 4, 0};
    for (int i = 0; i < 6; ++i) career.opponents[i + 5].standings[0] = {points[i], 1};
    StandingOrder standings;
    std::uint32_t seed = 1;
    award_race(career, race_grid(career), seed, standings);
    require(career.opponents[9].standings[0].club == 2 && career.opponents[8].standings[0].club == 1,
            "The previous leader also wins a promotion tie in a fully simulated club");
}

void successive_seasons() {
    for (const auto discipline : {Discipline::Downhill, Discipline::BigAir, Discipline::Halfpipe}) {
        const auto column = std::size_t(discipline);
        auto career = field(1, 5);
        career.human.name = "Nora";
        career.human.standings[column].club = 2;
        constexpr std::array clubs{3, 2, 1, 2, 1};
        constexpr std::array ratings{0.8f, 0.1f, 0.3f, 0.6f, 0.4f};
        for (std::size_t id = 0; id < clubs.size(); ++id) {
            career.opponents[id].standings[column].club = clubs[id];
            career.opponents[id].rating = ratings[id];
        }
        StandingOrder standings;
        std::uint32_t seed = 1;
        const auto human = career.opponents.size();
        const std::array first_order{human, std::size_t{1}, std::size_t{3}};
        const auto first = award_race(career, first_order, seed, standings, discipline);
        require(first.place == 1 && first.points == 10 &&
                career.opponents[0].standings[column].points == 0 &&
                career.opponents[2].standings[column].points == 0 &&
                career.opponents[4].standings[column].points == 2 && seed == 415139642u,
                "A three-starter heat awards only its posted places and still draws both other clubs");
        award_race(career, first_order, seed, standings, discipline);
        const auto promotion = award_race(career, first_order, seed, standings, discipline);
        require(promotion.ceremony && promotion.standing == 1 && promotion.ranking.size() == 3 &&
                promotion.ranking.front().points == 30 &&
                club_ranking(career, discipline, standings) == std::vector<std::size_t>{0, 1, 3, human},
                "The new club starts in roster order with a former opponent from another club");

        const std::array<std::array<std::size_t, 4>, 3> finishes{{
            {human, 1, 0, 3}, {1, 3, 0, human}, {0, human, 3, 1}
        }};
        award_race(career, finishes[0], seed, standings, discipline);
        award_race(career, finishes[1], seed, standings, discipline);
        const auto relegation = award_race(career, finishes[2], seed, standings, discipline);
        require(relegation.ceremony && relegation.previous_club == 3 && relegation.standing == 2 &&
                relegation.ranking.size() == 4 && relegation.ranking[0].name == "1" &&
                relegation.ranking[1].name == "Nora" && relegation.ranking[2].name == "0" &&
                relegation.ranking[0].points == 18 && relegation.ranking[1].points == 18 &&
                relegation.ranking[2].points == 18 && career.opponents[1].standings[column] == ClubStanding{0, 3},
                "Of three riders tied for the one safe place, the previous leader stays, not the highest-rated rival");
        require(career.human.standings[column] == ClubStanding{0, 2} &&
                race_grid(career, discipline) == std::vector<std::size_t>{0, 3, human} && seed == 2800339366u,
                "The next grid uses both clubs' transfers and the same stream of unplayed prizes");
        for (std::size_t id = 0; id < ratings.size(); ++id)
            require(career.opponents[id].rating == ratings[id], "Season transfers must preserve CPU ratings");
    }
}

void boundaries() {
    std::uint32_t seed = 9;
    StandingOrder standings;
    for (int club : {1, 2, 3}) {
        auto career = field(club, 5);
        career.completed[0] = 2;
        const auto last = award_race(career, race_grid(career), seed, standings);
        require(last.standing == 6 && career.human.standings[0].club == (club == 1 ? 1 : club - 1),
                "Bottom three drop one division unless already in the lowest club");
    }
    auto top = field(3, 5);
    const std::size_t order[]{5, 0, 1, 2, 3, 4};
    for (int race = 0; race < 3; ++race) {
        const auto result = award_race(top, order, seed, standings);
        require(result.ceremony == (race == 2) && result.standing == 1, "Round lasts three races");
    }
    require(top.human.standings[0] == ClubStanding{0, 3} && top.completed[0] == 0,
            "A top club win restarts the championship without a fourth club");
    auto small = field(3, 2);
    small.completed[0] = 2;
    const auto short_heat = award_race(small, race_grid(small), seed, standings);
    require(short_heat.place == 3 && small.human.standings[0].club == 3 && seed == 9,
            "A short grid has no phantom racers and a club of three has no relegation");
}

void combined_award_overflow() {
    auto career = field(1, 2);
    career.opponents[1].name = career.opponents[0].name;
    career.opponents[0].standings[0].points = std::numeric_limits<int>::max() - 10;
    const auto before = career;
    std::uint32_t seed = 3;
    StandingOrder standings;
    try {
        award_race(career, race_grid(career), seed, standings);
    } catch (const std::invalid_argument&) {
        require(career == before && seed == 3 && standings == StandingOrder{},
                "Combined award overflow modified the standings");
        return;
    }
    throw std::runtime_error("Combined awards overflowed a single named row");
}

void malformed() {
    auto career = field(1, 7);
    career.opponents[1].standings[0].club = 2;
    career.completed[0] = 2;
    const auto before = career;
    std::uint32_t seed = 42;
    StandingOrder standings;
    require(race_grid(career) == std::vector<std::size_t>{0, 2, 3, 4, 5, 7},
            "Grid must skip other clubs and stop after five rivals");
    for (const auto& order : std::vector<std::vector<std::size_t>>{
             {}, {0, 2, 3, 4, 5}, {0, 2, 3, 4, 5, 7, 7}, {0, 2, 3, 4, 7, 7},
             {0, 2, 3, 4, 5, 8}, {0, 1, 3, 4, 5, 7}, {0, 2, 3, 4, 6, 7}}) {
        bool rejected = false;
        try { award_race(career, order, seed, standings); }
        catch (const std::invalid_argument&) { rejected = true; }
        require(rejected && career == before && seed == 42 && standings == StandingOrder{},
                "Malformed results must not affect the ceremony, standings or random state");
    }
}
} // namespace

int main() try {
    scores_and_draws();
    repeated_names();
    combined_award_overflow();
    ceremony();
    ceremony_predictions();
    independent_series();
    podium_tie();
    consecutive_ties();
    simulated_promotion();
    successive_seasons();
    boundaries();
    malformed();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
