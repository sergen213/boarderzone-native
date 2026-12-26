#include "championship.hpp"
#include "course_view.hpp"
#include "time_attack.hpp"
#include <algorithm>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace boarder {
namespace {
using nlohmann::json;

QualifyingResult judged_score(const json& ride) {
    const auto& score = ride.at("score");
    return {.score = score.at("total").get<float>(), .finished = true,
            .components = {score.at("amplitude").get<float>(), score.at("non_rotation").get<float>(),
                           score.at("rotation").get<float>(), score.at("technical").get<float>()}};
}

void finish_exhibition(const Installation& game, Championship& session, Discipline discipline, json& report) {
    const auto entrants = race_grid(session.career, discipline);
    const auto& ride = report.at("ride");
    // B 437745..437786: confirmed Quit skips the judge and awards the
    // untouched grid. Retire calls 4395b0, but G posts no score until finish.
    Qualification event;
    if (ride.at("phase") != "finished" && ride.value("menu_action", "") == "ID_QUIT_OEE") {
        event.order = entrants;
        event.results.resize(entrants.size());
    } else {
        const auto human = ride.at("phase") == "finished" ? judged_score(ride) : QualifyingResult{};
        event = judge_event(game, session.career, discipline, human, session.seed);
    }
    auto& results = report["results"] = json::array();
    for (const auto id : event.order) {
        const auto& rider = session.player(id);
        const auto& row = event.results.at(std::ranges::find(entrants, id) - entrants.begin());
        results.push_back({{"place", results.size() + 1}, {"name", rider.name}, {"score", row.score},
                           {"components", row.components}, {"human", &rider == &session.career.human}});
    }
    if (!event.defaulted_file.empty()) report["defaulted_file"] = event.defaulted_file;
    report["round"] = round_summary(award_race(session.career, event.order, session.seed, session.standings, discipline));
}
} // namespace

nlohmann::json run_career(const Installation& game, const fs::path& directory,
                          std::string_view action, ViewOptions& options) {
    auto session = load_championship(directory);
    session.recover_unlocks(game);
    auto& human = session.career.human;
    options.course = session.course();
    options.player = career_character(human);
    options.player_name = human.name;
    options.board = career_board(human);
    using Event = ViewOptions::CareerEvent;
    using LightingDraw = Championship::LightingDraw;
    nlohmann::json report;
    const auto launch = [&](std::string_view lighting, Championship* race = nullptr) -> json& {
        // A diagnostic --weather changes only this ride, never the draw or the saved daytime.
        if (options.weather.empty()) options.weather = lighting;
        auto& ride = report["ride"] = play_course(game, options, race);
        ride["weather"] = options.weather;
        return ride;
    };
    if (action == "air-event" || action == "pipe-event" || action == "air-practice" || action == "pipe-practice") {
        if (session.qualifier) throw std::runtime_error("Finish your qualified downhill race before entering an Exhibition");
        const auto discipline = action.starts_with("air-") ? Discipline::BigAir : Discipline::Halfpipe;
        const bool practice = action.ends_with("-practice");
        session.enter_series(discipline);
        options.course = event_course(session.career, discipline);
        options.career_event = practice ? Event::practice : Event::exhibition;
        auto& ride = launch(session.draw_lighting(LightingDraw::Exhibition));
        ride["mode"] = practice ? "experimental_exhibition_practice" : "experimental_exhibition";
        const auto choice = ride.value("menu_action", "");
        if (!practice && (ride.at("phase") == "finished" || choice == "ID_IN_GAME_RETIRE_RACE" || choice == "ID_QUIT_OEE"))
            finish_exhibition(game, session, discipline, report);
    } else if (action == "practice" || action == "race") {
        const bool race = action == "race";
        session.enter_series(Discipline::Downhill);
        options.career_event = race ? Event::downhill : Event::practice;
        if (race && !session.qualifier) throw std::runtime_error("Qualify or skip qualifying before racing");
        // B/E 41e9e6 uses the current daytime, even after skipping qualification.
        auto& ride = race ? launch(session.lighting, &session) : launch(session.draw_lighting(LightingDraw::Downhill));
        if (race && ride.contains("round")) {
            report["round"] = std::move(ride.at("round"));
            ride.erase("round");
        } else if (!race) ride["mode"] = "experimental_championship_practice";
    } else {
        if (session.qualifier) throw std::runtime_error("Already qualified: race before qualifying again");
        auto type = parse_qualifier(action);
        QualifyingResult result;
        if (type != Qualifier::Skip) {
            options.course = qualifier_course(options.course, type);
            options.career_event = Event::qualification;
            options.time_qualifier = type == Qualifier::Time;
            const auto& ride = launch(session.draw_lighting(LightingDraw::Qualification));
            if (ride.value("menu_action", "") == "ID_IN_GAME_SKIP_QUALIFICATION") type = Qualifier::Skip;
            else if (ride.at("phase") == "finished") {
                if (options.time_qualifier)
                    result = {.seconds = time_attack_seconds(ride.at("elapsed").get<float>()), .finished = true};
                else result = judged_score(ride);
            }
        }
        if (type == Qualifier::Skip || result.finished) session.qualify_for_race(game, type, result);
        else session.enter_series(Discipline::Downhill);
    }
    // Practice and abandoned qualifiers/exhibitions still consumed a launch draw.
    // Only an unfinished downhill race leaves the session untouched.
    if (action != "race" || report.contains("round")) save_championship(directory, session);
    report["championship"] = session.summary();
    return report;
}
} // namespace boarder
