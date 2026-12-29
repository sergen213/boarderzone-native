#include "championship_probe.hpp"
#include "diagnostic_pilot.hpp"
#include "race_field.hpp"
#include "timed_qualification.hpp"
#include "trajectory.hpp"

#include <algorithm>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace boarder {
namespace {
using nlohmann::json;

void reopen(const fs::path& profile, Championship& session) {
    const auto revision = session.revision;
    save_championship(profile, session);
    auto restored = load_championship(profile);
    if (restored.revision != revision + 1 || restored.seed != session.seed ||
        restored.qualifying_placement != session.qualifying_placement ||
        restored.qualifying_observer != session.qualifying_observer ||
        restored.career != session.career || restored.standings != session.standings ||
        restored.summary() != session.summary())
        throw std::runtime_error("Championship grid, placement, camera, standings or next draw changed on reload: " + session.course());
    session = std::move(restored);
}

void drive(const LiveRide& ride, const std::vector<TrackPoint>& line, auto& controller, bool racing_field) {
    DiagnosticPilot pilot(line);
    const auto& frame = ride.frame();
    while (!frame.terminal() && frame.tick < 22000) {
        const auto command = pilot.steer(frame.tick, frame, false, racing_field);
        controller.step(command.keys, command.recover);
    }
}

json qualify_round(const Installation& game, Championship& session, const std::vector<TrackPoint>& line) {
    const auto course = session.course();
    const auto& rider = session.career.human;
    const auto lighting = session.draw_lighting(Championship::LightingDraw::Qualification);
    const auto character = career_character(rider);
    const auto seed = session.fixed_clock.value_or(1);
    std::optional<SnowField> origin;
    LiveRide ride(game, course, character, career_board(rider), lighting, false,
                  RaceDistance::FirstCheckpoint, false, RideLoad{seed, &origin});
    TimedQualification timed(game, ride, course, character, std::move(origin), 0);
    drive(ride, line, timed, false);
    const auto& frame = ride.frame();
    if (frame.phase != RacePhase::finished || frame.results[0] <= 0 || frame.results[0] != frame.elapsed ||
        frame.results[1] != 0 || frame.results[2] != 0)
        throw std::runtime_error("Time qualification did not stop at checkpoint one: " + course);
    timed.project_runout();
    const auto split = ride.posted_times().front();
    const int points = rider.standings[0].points;
    session.seed = timed.random_state();
    session.qualify_for_race(game, Qualifier::Time,
                             {.seconds = split, .finished = true, .finish_seconds = time_attack_seconds(frame.elapsed)});
    if (rider.standings[0].points != points || session.course() != course || session.grid.order.size() != 6 ||
        session.grid.results.back().seconds != split)
        throw std::runtime_error("Time qualification did not establish a six-rider grid without awards: " + course);
    session.qualifying_placement = ride.placement_seed();
    session.qualifying_observer = timed.observer_history();
    json grid = json::array();
    for (const auto id : session.grid.order) grid.push_back(session.player(id).name);
    return {{"course", course}, {"weather", lighting}, {"qualifying_tick", frame.tick},
            {"qualifying_seconds", split}, {"grid", std::move(grid)}};
}

void race_round(const Installation& game, Championship& session, const std::vector<TrackPoint>& line, json& event) {
    const auto course = session.course();
    const auto& rider = session.career.human;
    LiveRide ride(game, course, career_character(rider), career_board(rider), session.lighting, false,
                  RaceDistance::Full, false, RideLoad{session.qualifying_placement.value()});
    RaceField field(game, session, ride);
    if (session.qualifying_observer.samples.empty() || field.draw().observer != session.qualifying_observer)
        throw std::runtime_error("Championship lost the qualifying camera history: " + course);
    for (std::size_t lane = 0; lane < field.size(); ++lane) {
        if (!field.active(lane) || field.player(lane).name != event.at("grid").at(lane).get_ref<const std::string&>())
            throw std::runtime_error("Missing or displaced Championship starter: " + course);
    }
    drive(ride, line, field, true);
    const auto& frame = ride.frame();
    const auto& splits = frame.results;
    if (frame.phase != RacePhase::finished || !(0 < splits[0] && splits[0] < splits[1] && splits[1] < splits[2]) ||
        field.results().size() != 6 || !field.rank())
        throw std::runtime_error("Championship did not finish with two splits and a classified field: " + course);
    event["finish_tick"] = frame.tick;
    event["splits"] = splits;
    event["rivals_crossed"] = std::ranges::count_if(field.results(), [&](const RaceResult& result) {
        return result.lane != field.human_lane() && result.crossed;
    });
    const auto rank = field.rank();
    const auto points = rider.standings[0].points;
    const auto completed = session.career.completed[0];
    const auto award = field.commit(session);
    const bool final = completed == 2;
    if (award.place != int(rank) || award.ceremony != final || session.qualifier || session.qualifying_placement ||
        !session.qualifying_observer.samples.empty() ||
        session.career.completed[0] != (final ? 0 : completed + 1) ||
        rider.standings[0].points != (final ? 0 : points + award.points))
        throw std::runtime_error("Championship points, place or round transition disagree with finish: " + course);
    if (final && (award.standing < 1 || std::size_t(award.standing) > award.ranking.size() ||
                  award.ranking[award.standing - 1].name != rider.name ||
                  award.ranking[award.standing - 1].points != points + award.points))
        throw std::runtime_error("Season standings lost the player's accumulated points");
    event["round"] = round_summary(award);
}
} // namespace

nlohmann::json check_championship_series(const Installation& game, const fs::path& profile) {
    auto session = load_championship(profile);
    json races = json::array();
    for (const auto mountain : {"alpine", "forest", "village"}) {
        const auto course = session.course();
        if (course != std::string("data/levels/") + mountain + "/tracks/easy/resource_config.txt")
            throw std::runtime_error("Unexpected Club 1 Championship course: " + course);
        const auto reference = course_content_directory(course) + "replays/replay_0.dat";
        if (!game.files().contains(reference))
            return {{"status", "BLOCKED"}, {"missing", reference}, {"races", std::move(races)}};
        const auto line = read_trajectory(game.require(reference));
        auto event = qualify_round(game, session, line);
        reopen(profile, session);
        race_round(game, session, line, event);
        reopen(profile, session);
        races.push_back(std::move(event));
    }
    return {{"status", "PASS"}, {"races", std::move(races)}, {"revision", session.revision},
            {"next_club", session.career.human.standings[0].club}, {"next_course", session.course()}};
}
} // namespace boarder
