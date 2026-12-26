#include "career.hpp"
#include <algorithm>
#include <limits>
#include <stdexcept>

namespace boarder {
namespace {
constexpr std::array prizes{10, 6, 4, 2, 1, 0};
using Grid = std::array<std::size_t, prizes.size()>;

std::span<const std::size_t> fill_grid(const Career& career, Grid& grid, std::size_t column) {
    const int club = career.human.standings[column].club;
    std::size_t count = 0;
    for (std::size_t i = 0; i < career.opponents.size() && count < grid.size() - 1; ++i) {
        if (career.opponents[i].standings[column].club == club) grid[count++] = i;
    }
    grid[count++] = career.opponents.size();
    return {grid.data(), count};
}

// The other heat in the active club and both heats in each other club
// have one prize per place. Erase in order so later draws use the same slots.
struct PrizePool {
    std::array<int, 2 * prizes.size()> values;
    unsigned remaining = 0;

    void add_heat() {
        for (int prize : prizes) values[remaining++] = prize;
    }

    int draw(std::uint32_t& seed) {
        if (!remaining) return 0;
        const unsigned slot = career_random(seed) % remaining;
        const int points = values[slot];
        --remaining;
        for (unsigned i = slot; i < remaining; ++i) values[i] = values[i + 1];
        return points;
    }
};

void check_standing(const ClubStanding& row) {
    if (row.club < 1 || row.club > 3 || row.points < 0 ||
        row.points > std::numeric_limits<int>::max() - prizes.front())
        throw std::invalid_argument("Invalid club standing");
}

auto& rider(auto& career, std::size_t id) {
    return id == career.opponents.size() ? career.human : career.opponents.at(id);
}

// B 43c4c4 / 43c7d3: a merge takes the later rider only for strictly more points.
void rank_clubs(const Career& career, std::size_t column, std::vector<std::size_t>& ranking) {
    std::ranges::stable_sort(ranking, [&](std::size_t i, std::size_t j) {
        const auto& a = rider(career, i).standings[column];
        const auto& b = rider(career, j).standings[column];
        return a.club == b.club ? a.points > b.points : a.club < b.club;
    });
}

void finish_round(Career& career, std::size_t column, std::span<const std::size_t> ranking) {
    auto standing = [&](std::size_t id) -> ClubStanding& { return rider(career, id).standings[column]; };
    for (std::size_t first = 0; first < ranking.size();) {
        std::size_t end = first + 1;
        while (end < ranking.size() && standing(ranking[end]).club == standing(ranking[first]).club) ++end;
        for (std::size_t i = first; i < end; ++i) {
            auto& row = standing(ranking[i]);
            if (i - first < 3 && row.club < 3) ++row.club;
            // The original unsigned rank > count - 4 never demotes a club of 1–3.
            else if (end - first >= 4 && end - i <= 3 && row.club > 1) --row.club;
            row.points = 0;
        }
        first = end;
    }
}
} // namespace

std::vector<std::size_t> race_grid(const Career& career, Discipline discipline) {
    Grid grid;
    const auto entries = fill_grid(career, grid, static_cast<std::size_t>(discipline));
    return {entries.begin(), entries.end()};
}

std::vector<std::size_t> club_ranking(const Career& career, Discipline discipline, const StandingOrder& standings) {
    const auto column = static_cast<std::size_t>(discipline);
    const auto& ranking = standings.disciplines[column];
    const int club = career.human.standings[column].club;
    std::vector<std::size_t> members;
    if (ranking.empty()) {
        for (std::size_t i = 0; i < career.opponents.size(); ++i)
            if (career.opponents[i].standings[column].club == club) members.push_back(i);
        members.push_back(career.opponents.size());
        rank_clubs(career, column, members);
    } else {
        for (const auto id : ranking)
            if (rider(career, id).standings[column].club == club) members.push_back(id);
    }
    return members;
}

RoundResult award_race(Career& career, std::span<const std::size_t> finish_order, std::uint32_t& seed,
                       StandingOrder& standings, Discipline discipline) {
    const auto column = static_cast<std::size_t>(discipline);
    // The original save has an extra counter between downhill and the two trick series.
    auto& completed = career.completed[discipline == Discipline::Downhill ? 0 : column + 1];
    if (completed >= 3) throw std::invalid_argument("Invalid number of completed races");
    Grid grid;
    if (!std::ranges::is_permutation(finish_order, fill_grid(career, grid, column)))
        throw std::invalid_argument("Finish order must contain each starter exactly once");
    auto& human = career.human.standings[column];
    check_standing(human);
    for (const auto& opponent : career.opponents) check_standing(opponent.standings[column]);

    RoundResult result;
    result.previous_club = human.club;
    const auto place = std::ranges::find(finish_order, career.opponents.size()) - finish_order.begin();
    result.place = static_cast<int>(place) + 1;
    result.points = prizes[place];

    // B 41c60d / 43605e: only a newly opened table starts in roster order.
    auto& ranking = standings.disciplines[column];
    if (ranking.empty()) {
        ranking.reserve(career.opponents.size() + 1);
        for (std::size_t i = 0; i <= career.opponents.size(); ++i) ranking.push_back(i);
        rank_clubs(career, column, ranking);
    }

    // B 41f275 / 43786e: rank the played heat first. A simulated rival
    // catching a starter on points must not undo this intermediate order.
    for (std::size_t i = 0; i < finish_order.size(); ++i)
        rider(career, finish_order[i]).standings[column].points += prizes[i];
    rank_clubs(career, column, ranking);
    if (finish_order.size() < ranking.size()) {
        std::array<PrizePool, 3> pools;
        for (int club = 1; club <= 3; ++club) {
            pools[club - 1].add_heat();
            if (club != human.club) pools[club - 1].add_heat();
        }
        for (std::size_t i = 0; i < career.opponents.size(); ++i) {
            if (std::ranges::contains(finish_order, i)) continue;
            auto& row = career.opponents[i].standings[column];
            row.points += pools[row.club - 1].draw(seed);
        }
        // B 42097f / 438b83: merge the other heats, then rank again.
        rank_clubs(career, column, ranking);
    }

    result.ceremony = ++completed == 3;
    // B 41fb93 / 437c67: present the completed club before transfers.
    int position = 0;
    for (const auto id : ranking) {
        const auto& player = rider(career, id);
        const auto& row = player.standings[column];
        if (row.club != human.club) continue;
        ++position;
        if (id == career.opponents.size()) result.standing = position;
        if (result.ceremony) result.ranking.push_back({player.name, row.points});
        else if (result.standing) break;
    }
    if (result.ceremony) {
        finish_round(career, column, ranking);
        completed = 0;
        ranking.clear();
    }
    return result;
}
} // namespace boarder
