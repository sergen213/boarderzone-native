#include "qualification.hpp"
#include "installation.hpp"
#include "world_config.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace boarder {
namespace {
const char* trick_config(Qualifier type) {
    return type == Qualifier::BigAir ? "/ramp/resource_config.txt" : "/halfpipe/resource_config.txt";
}

Qualifier event_type(Discipline discipline) {
    if (discipline == Discipline::BigAir) return Qualifier::BigAir;
    if (discipline == Discipline::Halfpipe) return Qualifier::Halfpipe;
    throw std::invalid_argument("Exhibition requires Big Air or Halfpipe");
}

// B 462364 selects 53-bit arithmetic. The constants and explicit memory
// stores in the front end are single precision.
double random_fraction(std::uint32_t& seed) {
    return static_cast<double>(career_random(seed) % 1000) * 0.001f;
}

enum class JudgePair { BigAir, Halfpipe, EuropeanHalfpipeSecond };

void split_score(JudgePair pair, double total, double fraction, float& first, float& second) {
    // Adjust the fraction, not the stored marks. Big Air stops after
    // transferring the first excess.
    const double part = total * fraction;
    if (part > 10) fraction -= (part - 10) / total;
    if (part <= 10 || pair != JudgePair::BigAir) {
        // EU 421e58 / 439d8a retests the adjusted non-rotation mark
        // instead of technical merit, so technical merit can exceed ten.
        const double other = total * (1 - fraction);
        const double checked = pair == JudgePair::EuropeanHalfpipeSecond ? total * fraction : other;
        if (checked > 10) fraction += (other - 10) / total;
    }
    first = static_cast<float>(total * fraction);
    second = static_cast<float>(total * (1 - fraction));
}

void generate_scores(std::span<QualifyingResult> rivals, const Settings& settings, Qualifier type,
                     const Installation& game, std::uint32_t& seed) {
    // B 421807 / 439769 register the same defaults before loading the file.
    const float minimum = number(settings, "min", 0), maximum = number(settings, "max", 10);
    const float variance = number(settings, "variance", 1);
    if (maximum < minimum) throw std::runtime_error("Invalid judge score limits");
    constexpr std::array keys{"score_0", "score_1", "score_2", "score_3", "score_4"};
    std::array<float, keys.size()> bases;
    for (std::size_t i = 0; i < rivals.size(); ++i) bases[i] = number(settings, keys[i], 0);
    const auto second_pair = type == Qualifier::Halfpipe && game_edition(game) == "Supreme Snowboarding"
        ? JudgePair::EuropeanHalfpipeSecond : JudgePair::Halfpipe;

    for (std::size_t i = 0; i < rivals.size(); ++i) {
        auto& row = rivals[i];
        const auto angle = static_cast<long double>(career_random(seed) % 10000) * 0.001f;
        const double variation = static_cast<double>(std::sin(angle) * variance);
        const double score = bases[i] + variation;
        // B 421d61 / 439c9f compare the register with min, then reload for max.
        row.score = score < minimum ? minimum : std::min(static_cast<float>(score), maximum);
        row.finished = true;

        auto& parts = row.components;
        if (type == Qualifier::BigAir) {
            split_score(JudgePair::BigAir, row.score, random_fraction(seed), parts[0], parts[3]);
        } else {
            // Only the first fraction spills to float across the next draw.
            const float first = static_cast<float>(random_fraction(seed));
            const double second = random_fraction(seed);
            const double half = row.score * 0.5;
            split_score(JudgePair::Halfpipe, static_cast<float>(half), first, parts[0], parts[2]);
            split_score(second_pair, half, second, parts[1], parts[3]);
        }
    }
}

void generate_times(std::span<QualifyingResult> rivals, const Settings& settings, std::uint32_t& seed) {
    const float minimum = number(settings, "ai_minimum_time", 40);
    const float maximum = number(settings, "ai_maximum_time", 60);
    if (maximum < minimum) throw std::runtime_error("Invalid qualification time limits");
    const double range = static_cast<double>(maximum) - minimum;
    for (auto& row : rivals) {
        const auto seconds = static_cast<float>(minimum + range * (career_random(seed) % 10000) * 0.0001f);
        row.seconds = row.finish_seconds = seconds;
        row.finished = true;
    }
}

void rank(Qualification& round, Qualifier type, std::span<std::size_t> replay_order) {
    // Extract each winner without reordering the remaining rows. Keep the
    // raw results in their original slots for reporting.
    std::array<std::size_t, 6> slots{0, 1, 2, 3, 4, 5};
    const auto place_riders = [&](auto beats) {
        for (std::size_t place = 0; place < round.order.size(); ++place) {
            auto best = place;
            for (auto next = place + 1; next < round.order.size(); ++next)
                if (beats(round.results[slots[next]], round.results[slots[best]])) best = next;
            if (best == place) continue;
            std::rotate(slots.begin() + place, slots.begin() + best, slots.begin() + best + 1);
            std::rotate(round.order.begin() + place, round.order.begin() + best, round.order.begin() + best + 1);
        }
    };
    const auto place_by_time = [&](float QualifyingResult::*clock) {
        place_riders([=](const QualifyingResult& candidate, const QualifyingResult& leader) {
            return candidate.finished && candidate.*clock < leader.*clock;
        });
    };
    // B/E 424e4f places replay rows by first split. After the ride, 41e723
    // seeds the downhill grid by finish time, inheriting ties from that order.
    if (type == Qualifier::Time) place_by_time(&QualifyingResult::seconds);
    else place_riders([](const QualifyingResult& candidate, const QualifyingResult& leader) {
        return candidate.score > leader.score;
    });
    if (!replay_order.empty()) std::ranges::copy(round.order, replay_order.begin());
    if (type == Qualifier::Time) place_by_time(&QualifyingResult::finish_seconds);
}

Qualification judge(const Installation& game, const Career& career, Discipline discipline, Qualifier type,
                    std::string_view downhill_config, QualifyingResult human, std::uint32_t& seed,
                    std::span<std::size_t> replay_order = {}) {
    Qualification round;
    round.order = race_grid(career, discipline);
    round.results.resize(round.order.size());
    const auto rivals = std::span(round.order).first(round.order.size() - 1);
    if (type == Qualifier::Skip && human.finished) {
        // G 100853d5 posts to the first matching name, or the last row (the
        // player) if no rival matches. B/E 41e4fd / 41e60f seed by the posted
        // trick totals even if Skip has bypassed the judges.
        const auto posted = std::ranges::find(rivals, career.human.name,
            [&](std::size_t id) -> const std::string& { return career.opponents[id].name; });
        round.results[posted - rivals.begin()] = human;
        rank(round, type, replay_order);
        return round;
    }
    if (type == Qualifier::Skip || rivals.empty()) {
        round.results.back() = human;
        if (!replay_order.empty()) std::ranges::copy(round.order, replay_order.begin());
        return round;
    }

    // The finish posts to the first matching name (G 100853d5), but the judges
    // keep the last match and regenerate the rest (B/E 4214e8, 421d12, 439c53).
    // With a namesake in the heat the posted result is overwritten, and the
    // last row keeps its initial zero result.
    if (!std::ranges::contains(rivals, career.human.name, [&](std::size_t id) -> const std::string& {
            return career.opponents[id].name;
        }))
        round.results.back() = human;

    const bool qualifying = discipline == Discipline::Downhill;
    const auto course = qualifying ? qualifier_course(downhill_config, type) : event_course(career, discipline);
    auto file = course_content_directory(course);
    if (type == Qualifier::Time) {
        file += "ai_times_config.txt";
    } else {
        const int club = career.human.standings[static_cast<std::size_t>(discipline)].club;
        file += qualifying ? "ai_qualification_club_" : "ai_oee_club_";
        file += std::to_string(club);
        file += "_config.txt";
    }

    // B 4213d1 / 421c6b / 439bcd skip loading an absent AI file. Do not
    // mistake an absent course or a broken settings file for that case.
    Settings settings;
    auto key = resource_key(file);
    if (const auto entry = game.files().find(key); entry != game.files().end()) {
        settings = read_settings(entry->second);
    } else {
        game.require(course);
        round.defaulted_file = std::move(key);
    }
    const auto marks = std::span(round.results).first(rivals.size());
    if (type == Qualifier::Time) generate_times(marks, settings, seed);
    else generate_scores(marks, settings, type, game, seed);
    rank(round, type, replay_order);
    return round;
}
} // namespace

std::string qualifier_course(std::string_view downhill_config, Qualifier type) {
    if (course_mode(downhill_config) != CourseMode::Downhill)
        throw std::invalid_argument("Qualification requires a downhill course");
    if (type == Qualifier::Skip || type == Qualifier::Time) return std::string(downhill_config);
    std::string mountain(downhill_config.substr(0, downhill_config.find("/tracks/")));
    mountain += trick_config(type);
    return mountain;
}

Qualification qualify(const Installation& game, std::string_view downhill_config, const Career& career,
                      Qualifier type, QualifyingResult human, std::uint32_t& seed,
                      std::span<std::size_t> replay_order) {
    return judge(game, career, Discipline::Downhill, type, downhill_config, human, seed, replay_order);
}

std::string event_course(const Career& career, Discipline discipline) {
    // B 436206: the club picks one mountain for all three events.
    constexpr std::array mountains{"alpine", "forest", "village"};
    const auto type = event_type(discipline);
    const int club = career.human.standings[static_cast<std::size_t>(discipline)].club;
    if (club < 1 || club > 3) throw std::invalid_argument("Invalid exhibition club");
    return std::string("data/levels/") + mountains[club - 1] + trick_config(type);
}

Qualification judge_event(const Installation& game, const Career& career, Discipline discipline,
                          QualifyingResult human, std::uint32_t& seed) {
    return judge(game, career, discipline, event_type(discipline), {}, human, seed);
}
} // namespace boarder
