#include "judged_event.hpp"
#include "course_view.hpp"
#include "club_stage.hpp"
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

} // namespace

void JudgedEvent::judge(const Installation& game, QualifyingResult human, bool quit) {
    const auto entrants = race_grid(session.career, qualifying ? Discipline::Downhill : discipline);
    const bool timed = discipline == Discipline::Downhill;
    std::array<std::size_t, 6> split_order;
    const auto replay_order = timed ? std::span(split_order).first(entrants.size()) : std::span<std::size_t>{};
    if (qualifying) {
        // B/E 426e10 -> 421060: qualification draws from the downhill
        // field and its qualifier settings, not the trick discipline's club.
        event = qualify(game, session.course(), session.career, qualifier(), human, session.seed, replay_order);
    } else if (quit) {
        // B/E 437745..437786: Quit before adjudication still awards the
        // posted field. During runout only the first matching player row
        // may already have a mark (G 100853d5); no rival draw occurs.
        event.order = entrants;
        event.results.resize(entrants.size());
        if (human.finished) {
            const auto posted = std::ranges::find(entrants, session.career.human.name,
                [&](std::size_t id) -> const std::string& { return session.player(id).name; });
            const auto slot = posted - entrants.begin();
            event.results[slot] = human;
            auto row = event.order.begin() + slot;
            if (human.score > 0) std::rotate(event.order.begin(), row, row + 1);
            else if (human.score < 0) std::rotate(row, row + 1, event.order.end());
        }
    } else {
        event = judge_event(game, session.career, discipline, human, session.seed);
    }
    rows = json::array();
    for (const auto id : timed ? std::span<const std::size_t>(replay_order) : std::span<const std::size_t>(event.order)) {
        const auto& rider = session.player(id);
        const auto& row = event.results.at(std::ranges::find(entrants, id) - entrants.begin());
        json result{{"place", rows.size() + 1}, {"name", rider.name}, {"human", &rider == &session.career.human}};
        if (timed) {
            result["seconds"] = row.seconds;
            result["finish_seconds"] = row.finish_seconds;
            result["finished"] = row.finished;
        } else {
            result["score"] = row.score;
            result["components"] = row.components;
        }
        rows.push_back(std::move(result));
    }
}

void JudgedEvent::settle(json& report) {
    report["results"] = std::move(rows);
    if (!event.defaulted_file.empty()) report["defaulted_file"] = event.defaulted_file;
    if (qualifying) {
        session.enter_series(Discipline::Downhill);
        session.grid = std::move(event);
        session.qualifier = qualifier();
    } else {
        report["round"] = round_summary(award_race(session.career, event.order, session.seed, session.standings, discipline));
    }
}

nlohmann::json run_career(const Installation& game, const fs::path& directory,
                          std::string_view action, ViewOptions& options,
                          ConfirmClubCeremony confirm_ceremony, ClubHandoff* handoff) {
    // Consume before loading so even a failed launch cannot replay a stage.
    ClubHandoff previous;
    if (handoff) previous = std::move(*handoff);
    auto session = load_championship(directory);
    session.recover_unlocks(game);
    // A later save supersedes the club menu's in-memory order.
    if (options.reopened_club_revision == session.revision)
        session.reopen_downhill_standings();
    auto& human = session.career.human;
    options.course = session.course();
    options.player = career_character(human);
    options.player_name = human.name;
    options.board = career_board(human);
    options.championship_practice_clock.reset();
    using Event = ViewOptions::CareerEvent;
    using LightingDraw = Championship::LightingDraw;
    std::unique_ptr<ClubStage> stage;
    // A recording describes a self-contained launch, not a live snow box.
    if (handoff && options.ride_script.empty() && options.record_ride.empty() && options.weather.empty()) {
        if ((action == "practice" || action == "time") && !session.qualifier) {
            stage = previous.consume_practice(game, directory, session);
            if (!stage) stage = std::make_unique<ClubStage>();
        } else if (action == "race") {
            stage = previous.consume(game, directory, session);
        }
    }
    previous.clear();
    // B/E 425a98 compares the launch strings after the next weather
    // draw. A matching Practice or Time re-entry shuffles without loading.
    const auto draw_lighting = [&](LightingDraw event) {
        if (!stage || !stage->track) return session.draw_lighting(event);
        const auto previous_lighting = session.lighting;
        const auto lighting = session.draw_lighting(event);
        if (lighting == previous_lighting) stage->shuffle_seed = session.seed;
        else stage = std::make_unique<ClubStage>();
        return lighting;
    };
    nlohmann::json report;
    const auto launch = [&](std::string_view lighting, Championship* race = nullptr,
                            JudgedEvent* judged = nullptr) -> json& {
        // A diagnostic --weather changes only this ride, never the draw or the saved daytime.
        if (options.weather.empty()) options.weather = lighting;
        auto& ride = report["ride"] = play_course(game, options, race, nullptr, judged, stage.get());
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
        JudgedEvent judged{session, discipline};
        auto& ride = launch(session.draw_lighting(LightingDraw::Exhibition), nullptr, practice ? nullptr : &judged);
        ride["mode"] = practice ? "experimental_exhibition_practice" : "experimental_exhibition";
        const auto choice = ride.value("menu_action", "");
        if (!practice && judged.event.order.empty() &&
            (choice == "ID_IN_GAME_RETIRE_RACE" || choice == "ID_QUIT_OEE")) {
            const auto human = ride.contains("score") ? judged_score(ride) : QualifyingResult{};
            judged.judge(game, human, choice == "ID_QUIT_OEE");
        }
        if (!judged.event.order.empty()) judged.settle(report);
    } else if (action == "practice" || action == "race") {
        const bool race = action == "race";
        session.enter_series(Discipline::Downhill);
        options.career_event = race ? Event::downhill : Event::practice;
        if (race && !session.qualifier) throw std::runtime_error("Qualify or skip qualifying before racing");
        if (!race) options.championship_practice_clock = session.load_clock();
        // B/E 41e9e6 uses the current daytime, even after skipping qualification.
        auto& ride = race ? launch(session.lighting, &session) : launch(draw_lighting(LightingDraw::Downhill));
        if (race && ride.contains("round")) {
            report["round"] = std::move(ride.at("round"));
            ride.erase("round");
        } else if (!race) {
            ride["mode"] = "experimental_championship_practice";
            // A previously earned grid still owns its launch. A solo v15
            // recording predates the Practice course stream.
            if (!session.qualifier && ride.contains("practice_seed"))
                session.seed = ride.at("practice_seed").get<std::uint32_t>();
        }
    } else {
        if (session.qualifier) throw std::runtime_error("Already qualified: race before qualifying again");
        const auto type = parse_qualifier(action);
        if (type == Qualifier::Skip) session.skip_qualification(game);
        else {
            options.course = qualifier_course(options.course, type);
            options.career_event = Event::qualification;
            options.time_qualifier = type == Qualifier::Time;
            const auto discipline = options.time_qualifier ? Discipline::Downhill :
                                    type == Qualifier::BigAir ? Discipline::BigAir : Discipline::Halfpipe;
            JudgedEvent judged{session, discipline, true};
            const auto& ride = launch(draw_lighting(LightingDraw::Qualification), nullptr, &judged);
            if (judged.event.order.empty() && ride.value("menu_action", "") == "ID_IN_GAME_SKIP_QUALIFICATION") {
                const auto posted = type != Qualifier::Time && ride.contains("score")
                    ? judged_score(ride) : QualifyingResult{};
                session.qualify_for_race(game, Qualifier::Skip, posted);
            } else if (!judged.event.order.empty()) judged.settle(report);
            else session.enter_series(Discipline::Downhill);
            if (session.qualifier) {
                session.cold_race = type != Qualifier::Time;
                session.qualifying_placement = judged.time_placement;
                session.qualifying_observer = std::move(judged.time_observer);
            }
        }
    }
    // B/E 41fb30: acknowledge the ceremony before publishing the transfers.
    // play_course has closed SDL; until confirmation the round is private to this run.
    if (confirm_ceremony && report.contains("round")) {
        const auto& round = report.at("round");
        if (round.at("ceremony").get<bool>()) {
            const int next_club = ceremony_club(round.at("previous_club").get<int>(),
                                               round.at("standing").get<int>());
            bool confirmed;
            try {
                confirmed = confirm_ceremony(game, round, action != "race", next_club);
            } catch (const std::exception& error) {
                throw std::runtime_error(std::string("Cannot show club ceremony; round not saved: ") + error.what());
            }
            if (!confirmed) throw std::runtime_error("Club ceremony was not confirmed; round not saved.");
        }
    }
    // Practice and abandoned qualifiers/exhibitions still consumed a launch draw.
    // Only an unfinished downhill race leaves the session untouched.
    if (action != "race" || report.contains("round")) save_championship(directory, session);
    report["championship"] = session.summary();
    if (stage && stage->track && action != "race") {
        // A qualified grid resumes its live scene only on the immediate
        // transition. Returning to Club or closing the window ends the ride.
        const auto choice = report.at("ride").value("menu_action", "");
        if (action == "practice" || choice == "ID_IN_GAME_QUALIFICATION_RACE" ||
            choice == "ID_IN_GAME_SKIP_QUALIFICATION")
            handoff->published(game, directory, session, std::move(stage));
    }
    return report;
}
} // namespace boarder
