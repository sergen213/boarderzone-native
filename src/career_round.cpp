#include "career.hpp"
#include <algorithm>
#include <limits>
#include <stdexcept>
#include <string_view>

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
void rank_clubs(const Career& career, std::size_t column, std::vector<std::size_t>& ranking,
                std::span<const int> points = {}) {
    std::ranges::stable_sort(ranking, [&](std::size_t i, std::size_t j) {
        const auto& a = rider(career, i).standings[column];
        const auto& b = rider(career, j).standings[column];
        if (a.club != b.club) return a.club < b.club;
        return points.empty() ? a.points > b.points : points[i] > points[j];
    });
}

void finish_round(Career& career, std::size_t column, std::span<const std::size_t> ranking, bool repeated_names) {
    auto standing = [&](std::size_t id) -> ClubStanding& { return rider(career, id).standings[column]; };
    for (std::size_t first = 0; first < ranking.size();) {
        std::size_t end = first + 1;
        while (end < ranking.size() && standing(ranking[end]).club == standing(ranking[first]).club) ++end;
        const auto members = ranking.subspan(first, end - first);
        const auto name = [&](std::size_t id) -> const std::string& { return rider(career, id).name; };
        for (std::size_t i = 0; i < members.size(); ++i) {
            auto& row = standing(members[i]);
            // B 43b4c7: a rider transfers at the first matching name in this club.
            const auto earlier = members.first(i);
            const auto rank = repeated_names
                ? std::size_t(std::ranges::find(earlier, name(members[i]), name) - earlier.begin()) : i;
            if (rank < 3 && row.club < 3) ++row.club;
            // The original unsigned rank > count - 4 never demotes a club of 1–3.
            else if (members.size() >= 4 && members.size() - rank <= 3 && row.club > 1) --row.club;
            row.points = 0;
        }
        first = end;
    }
}
} // namespace

int StandingOrder::points(const Career& career, std::size_t column, std::size_t id) const {
    const auto& live = live_points[column];
    return live.empty() ? rider(career, id).standings[column].points : live[id];
}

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

int ceremony_club(int previous_club, int standing) {
    // B 456965 / 45788f, E 456845 / 45776f: the message assumes twelve
    // riders even when the transfer uses a shorter or longer club table.
    if (standing <= 3 && previous_club < 3) return previous_club + 1;
    if (standing >= 10 && previous_club > 1) return previous_club - 1;
    return previous_club;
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
    const bool opening = ranking.empty();
    if (opening) {
        ranking.reserve(career.opponents.size() + 1);
        for (std::size_t i = 0; i <= career.opponents.size(); ++i) ranking.push_back(i);
        rank_clubs(career, column, ranking);
    }

    const auto name = [&](std::size_t id) -> const std::string& { return rider(career, id).name; };
    const auto key = [&](std::size_t id) {
        return std::pair{rider(career, id).standings[column].club, std::string_view(name(id))};
    };
    // B 43afd0 / 43b090 merge into the first matching name, not the
    // corresponding roster slot. A short AI name pool can wrap in one club.
    auto& live = standings.live_points[column];
    if (live.empty()) {
        for (auto it = ranking.begin(); it != ranking.end(); ++it) {
            if (std::ranges::find(ranking.begin(), it, key(*it), key) == it) continue;
            live.reserve(ranking.size());
            for (std::size_t id = 0; id < ranking.size(); ++id)
                live.push_back(rider(career, id).standings[column].points);
            break;
        }
    }
    const auto first_row = [&](std::size_t id) {
        return live.empty() ? id : *std::ranges::find(ranking, key(id), key);
    };
    // B 41f275 / 43786e: rank the played heat first. A simulated rival
    // catching a starter on points must not undo this intermediate order.
    if (!live.empty()) {
        for (const auto id : finish_order) {
            int available = std::numeric_limits<int>::max() - live[first_row(id)];
            for (std::size_t i = 0; i < finish_order.size(); ++i)
                if (name(finish_order[i]) == name(id)) available -= prizes[i];
            if (available < 0) {
                if (opening) standings.clear(column);
                throw std::invalid_argument("Invalid club standing");
            }
        }
    }
    for (std::size_t i = 0; i < finish_order.size(); ++i) {
        const auto id = finish_order[i];
        auto& points = live.empty() ? rider(career, id).standings[column].points : live[first_row(id)];
        points += prizes[i];
    }
    rank_clubs(career, column, ranking, live);
    if (finish_order.size() < ranking.size()) {
        std::array<PrizePool, 3> pools;
        for (int club = 1; club <= 3; ++club) {
            pools[club - 1].add_heat();
            if (club != human.club) pools[club - 1].add_heat();
        }
        for (std::size_t i = 0; i < career.opponents.size(); ++i) {
            // B 4206a3 / 43878f exclude every namesake, even in another club.
            if (std::ranges::contains(finish_order, name(i), name)) continue;
            auto& row = career.opponents[i].standings[column];
            row.points += pools[row.club - 1].draw(seed);
            if (!live.empty()) live[first_row(i)] = row.points;
        }
        // B 42097f / 438b83: merge the other heats, then rank again.
        rank_clubs(career, column, ranking, live);
    }

    // B 41f356..41f42e / 437a0d..437a44 visit every matching starter for
    // each table row. The last matching row becomes the saved total.
    if (!live.empty()) {
        for (const auto id : ranking) {
            if (rider(career, id).standings[column].club != human.club) continue;
            for (const auto starter : finish_order)
                if (name(id) == name(starter)) rider(career, starter).standings[column].points = live[id];
        }
    }

    result.ceremony = ++completed == 3;
    // B 41fb93 / 437c67: present the completed club before transfers.
    int position = 0;
    for (const auto id : ranking) {
        const auto& player = rider(career, id);
        const auto& row = player.standings[column];
        if (row.club != human.club) continue;
        ++position;
        if (!result.standing && player.name == career.human.name) result.standing = position;
        if (result.ceremony) result.ranking.push_back({player.name, standings.points(career, column, id)});
        else if (result.standing) break;
    }
    if (result.ceremony) {
        finish_round(career, column, ranking, !live.empty());
        completed = 0;
        standings.clear(column);
    }
    return result;
}
} // namespace boarder
