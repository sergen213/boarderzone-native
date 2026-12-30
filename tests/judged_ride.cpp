#include "championship.hpp"
#include "course_view.hpp"
#include "diagnostic_pilot.hpp"
#include "judged_event.hpp"
#include "judged_ride.hpp"
#include "live_ride.hpp"
#include "music_session.hpp"
#include "club_stage.hpp"
#include "race_field.hpp"
#include "review_actor.hpp"
#include "review_recording.hpp"
#include "rival_pilot.hpp"
#include "snapshot.hpp"
#include "start_body.hpp"
#include "time_attack.hpp"
#include "trajectory.hpp"
#include "workspace.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace {
using namespace boarder;
using nlohmann::json;

constexpr std::uint32_t cold_clock = 0x12345678, other_clock = 0x9abcdef0;
constexpr std::uint32_t old_seed = 1, other_old_seed = old_seed + 0x40000;

struct Event {
    std::string_view action, course, tape_mode, inputs;
    unsigned limit;
    bool qualifying;
};

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

struct Run {
    json report;
    Championship saved;
};

Run ride(const Installation& game, const Championship& initial, const Event& event,
         const fs::path& profile, const fs::path& script, const fs::path& record = {}) {
    auto session = initial;
    session.revision = 0; // Fork even an already-qualified generation into a new profile.
    save_championship(profile, session);
    ViewOptions options;
    // Keep the installed control fixtures at night, but still let the host draw its daytime.
    options.weather = "night";
    options.sample = event.limit;
    options.simulate_only = true;
    options.ride_script = script;
    options.record_ride = record;
    auto report = run_career(game, profile, event.action, options);
    auto saved = load_championship(profile);
    require(saved.revision == session.revision + 1 && saved.fixed_clock == initial.fixed_clock &&
                saved.summary() == report.at("championship"),
            "Judgment did not publish exactly one resumable generation");
    const auto& run = report.at("ride");
    require(options.course == event.course, "Career launched the wrong course");
    if (event.action == "practice") {
        require(run.at("mode") == "experimental_championship_practice" && !run.contains("score") &&
                    !report.contains("results") && !report.contains("round") &&
                    saved.career == initial.career && saved.standings == initial.standings,
                "Downhill practice judged the rider or changed season points");
        require(saved.qualifier == initial.qualifier && saved.cold_race == initial.cold_race &&
                    saved.grid.order == initial.grid.order && saved.summary().at("grid") == initial.summary().at("grid") &&
                    saved.qualifying_placement == initial.qualifying_placement &&
                    saved.qualifying_observer == initial.qualifying_observer,
                "Downhill practice displaced the pending race or its qualifying results");
        return {std::move(report), std::move(saved)};
    }
    require(run.at("phase") == "finished", "The installed controls did not finish the selected course");
    const auto& rows = report.at("results").get_ref<const json::array_t&>();
    const auto human = [](const json& row) { return row.at("human").get<bool>(); };
    const auto posted = std::ranges::find_if(rows, human);
    require(rows.size() == 6 && posted != rows.end() && std::ranges::count_if(rows, human) == 1,
            "Judgment did not post one human and five rivals");
    if (event.action == "time") {
        require(saved.qualifier == Qualifier::Time && !saved.cold_race && saved.qualifying_placement &&
                    !saved.qualifying_observer.samples.empty() && !report.contains("round") &&
                    saved.grid.order.size() == rows.size() && saved.grid.results.size() == rows.size() &&
                    posted->at("finished") == true && posted->at("seconds") > 0 &&
                    posted->at("seconds") == saved.grid.results.back().seconds &&
                    posted->at("finish_seconds") == saved.grid.results.back().finish_seconds,
                "Time qualification lost the split, field, placement or observer on reload");
        return {std::move(report), std::move(saved)};
    }
    const auto& score = run.at("score");
    require(std::ranges::any_of(rows, [&](const json& row) { return !human(row) && row.at("score") > 0; }),
            "Judgment did not score a rival");
    require(posted->at("score") == score.at("total") && posted->at("components") ==
                json::array({score.at("amplitude"), score.at("non_rotation"), score.at("rotation"), score.at("technical")}),
            "Judgment did not use the rider's posted mark");
    if (event.qualifying) {
        const auto& grid = report.at("championship").at("grid");
        require(saved.qualifier == Qualifier::BigAir && saved.cold_race && !saved.qualifying_placement &&
                    !report.contains("round") && grid.size() == rows.size(),
                "Big Air qualification did not save a cold downhill starting grid");
        for (std::size_t i = 0; i < rows.size(); ++i)
            require(grid[i].at("name") == rows[i].at("name") && grid[i].at("score") == rows[i].at("score") &&
                        grid[i].at("components") == rows[i].at("components"),
                    "The saved starting grid lost the judged rows");
    } else {
        const auto& round = report.at("round");
        const auto& pipe = saved.career.human.standings[std::size_t(Discipline::Halfpipe)];
        require(!saved.qualifier && !saved.cold_race && saved.career.completed[3] == 1 &&
                    round.at("place") == posted->at("place") && round.at("points") == pipe.points,
                "Halfpipe Exhibition did not save the judged round and points");
    }
    return {std::move(report), std::move(saved)};
}

void same_judgment(const Run& a, const Run& b, const char* message) {
    require(a.report == b.report && a.saved.seed == b.saved.seed && a.saved.career == b.saved.career &&
                a.saved.standings == b.saved.standings && a.saved.grid.order == b.saved.grid.order &&
                a.saved.qualifying_placement == b.saved.qualifying_placement &&
                a.saved.qualifying_observer == b.saved.qualifying_observer, message);
}

json rival_marks(const Run& run) {
    auto marks = json::array();
    for (const auto& row : run.report.at("results"))
        if (!row.at("human").get<bool>()) marks.push_back({row.at("name"), row.at("components"), row.at("score")});
    return marks;
}

json recording_header(std::ifstream& file, const Event& event, const Run& run) {
    std::string line;
    std::getline(file, line);
    const auto header = json::parse(line);
    const auto version = event.action == "time" ? 40 : event.action == "practice" ? 42 :
                         event.action == "pipe-event" ? 44 : 41;
    require(header.at("simulation_version") == version &&
                header.at(event.tape_mode) == true && header.at("qualifier_load_seed") == cold_clock,
            "The recording did not retain the simulation, event and pinned cold load");
    const auto crossing = run.report.at("ride").at("tick").get<unsigned>();
    const auto runout = header.at("qualifier_runout_ticks").get<unsigned>();
    require(runout > 0 && header.at("ticks") == crossing + runout,
            "A finished recording did not include every ride-out tick");
    return header;
}

void check_runout(const Installation& game, Championship& initial, const Event& event, const fs::path& directory,
                  const Run& normal) {
    const auto inputs = directory / "recover.jsonl";
    const auto tape = directory / "recovered.jsonl";
    // The report counts completed polls. Its frozen tick is the first zero-based ride-out poll.
    const auto& crossing = normal.report.at("ride");
    const json recovery{{"tick", crossing.at("tick")}, {"keys", {"recover"}}, {"stick", {-18357, 23144}}};
    write_new(inputs, std::string(event.inputs) + recovery.dump() + '\n');
    initial.fixed_clock = cold_clock;
    const auto recovered = ride(game, initial, event, directory / "recover", inputs, tape);
    std::ifstream file(tape);
    const auto header = recording_header(file, event, recovered);
    std::string line;
    unsigned recoveries = 0;
    while (std::getline(file, line)) {
        const auto command = json::parse(line);
        if (command.at("tick") < crossing.at("tick")) continue;
        require(command == recovery, "Unexpected ride-out tick, recovery or raw stick samples");
        ++recoveries;
    }
    require(header.at("version") == 2 && recoveries == 1,
            "The first ride-out poll did not record exactly one Return to Track");
    require(recovered.report.at("ride") == crossing, "Ride-out recovery changed the published crossing");
    require(recovered.saved.seed != normal.saved.seed && rival_marks(recovered) != rival_marks(normal),
            "Ride-out recovery did not affect the rival draw stream");
    initial.fixed_clock = other_clock;
    const auto replayed = ride(game, initial, event, directory / "recover-replay", tape);
    same_judgment(recovered, replayed, "Replaying ride-out controls changed the judged field or progression");
}

void check_review_snow(const JudgedRide& timed, const SnowField& expected, std::uint32_t seed) {
    const auto& snow = *timed.snow();
    require(timed.random_state() == seed && snow.center() == expected.center() &&
                std::ranges::equal(snow.particles(), expected.particles(), [](const auto& a, const auto& b) {
                    return a.position == b.position && a.ground == b.ground;
                }),
            "Club review used the wrong Paint pose, cycle count or draw stream");
}

// Use the installed Championship probe's steering line, never its pose or clock.
// v31 ended at the crossing and projected a neutral wait even with a key held.
void make_time_fixture(const Installation& game, const Championship& initial, const Event& event,
                       const fs::path& legacy) {
    const auto& human = initial.career.human;
    RideIdentity identity{game_edition(game), initial.course(), career_character(human), career_board(human), "night"};
    identity.time_qualifier = true;
    identity.qualifier_draw = QualifierDraw{cold_clock, 0, 0, true};
    RideRecorder recorder(legacy, identity);
    const auto line = read_trajectory(game.require(course_content_directory(identity.course) + "replays/replay_0.dat"));
    DiagnosticPilot pilot(line);
    std::optional<SnowField> origin;
    LiveRide rider(game, identity.course, identity.player, identity.board, identity.weather, false,
                   RaceDistance::FirstCheckpoint, false, RideLoad{cold_clock, &origin});
    JudgedRide timed(game, rider, identity.course, identity.player, std::move(origin), 0);
    const auto& frame = rider.frame();
    while (!frame.terminal() && frame.tick < event.limit) {
        auto command = pilot.steer(frame.tick, frame);
        timed.step(command.keys, command.recover);
        // Exercise held steering even if this edition's pilot coasts across the line.
        if (frame.crossed_finish()) command.keys = {.left = true};
        recorder.record(command.tick, command.keys, command.recover);
    }
    require(frame.phase == RacePhase::finished, "The installed steering line missed the qualifying split");
    // Unlike retained Club results, the v31 projection includes the last live Paint.
    require(timed.snow(), "Legacy Time fixture needs active snowfall");
    FinishRunout wait;
    std::optional<glm::vec3> last_flake;
    timed.project_runout([&](RideActions&, bool&) {
        wait.painted(SimulationFrame{0, 0, 1, 1, {}});
        if (wait.replay_due()) last_flake = timed.snow()->particles().front().position;
    });
    require(last_flake && *last_flake != timed.snow()->particles().front().position,
            "Legacy Time dropped its terminal virtual Paint");
    recorder.finish(timed.runout_ticks());
}

constexpr unsigned practice_ticks = 53, race_ticks = 21;

// Follow the two rides directly, without the Club handoff or career launcher.
json practice_field(const Installation& game, const Championship& previous, const Championship& next,
                    unsigned phase) {
    const auto course = previous.course();
    const auto character = career_character(previous.career.human);
    const auto board = career_board(previous.career.human);
    std::optional<SnowField> snow;
    LiveRide practice(game, course, character, board, previous.lighting, false, RaceDistance::Full, false,
                      RideLoad{previous.load_clock(), &snow, true});
    JudgedRide timed(game, practice, course, character, std::move(snow), phase);
    for (unsigned i = 0; i < practice_ticks; ++i) timed.step({});
    require(previous.seed == timed.random_state(), "Practice did not publish its final draw before Skip");

    // G 10140920 / 10140880 reshuffles the lists after the grid draw, without a cold load.
    auto music = timed.take_music();
    music.shuffle_seed = next.seed;
    RaceDraw draw{music.route_seed(), 0, timed.observer_history(), timed.sound_phase()};
    LiveRide human(game, course, character, board, previous.lighting, false, RaceDistance::Full, false,
                   RideLoad{practice.placement_seed()});
    auto retained = timed.take_snow();
    RaceField field(game, next, human, std::move(draw), &retained);
    field.paint_launch_snow(timed.observer_pose().forward);
    for (unsigned i = 0; i < race_ticks; ++i) field.step({}, false);
    return {{"field", field.report()},
            {"retained_practice", {{"seed", field.random_state()}, {"sound_phase", field.sound_phase()}}}};
}

void check_practice_review(const Installation& game, Championship session, const fs::path& profile) {
    session.lighting = "night";
    save_championship(profile, session);
    const auto course = session.course();
    const auto character = career_character(session.career.human);
    std::optional<SnowField> snow;
    LiveRide ride(game, course, character, career_board(session.career.human), session.lighting, false,
                  RaceDistance::Full, false, RideLoad{session.load_clock(), &snow, true});
    require(snow.has_value(), "Practice review fixture needs active snowfall");
    ride.enable_review();
    unsigned phase = RideAudioClock::calls_per_dispatch - 1;
    JudgedRide timed(game, ride, course, character, std::move(snow), phase);
    timed.retain_club_course();
    timed.set_practice_runout(0);
    LiveCamera camera(game, ride, course_content_directory(course), 1, 1, false, true);
    const auto compare = [&] {
        const auto& actual = timed.observer();
        require(actual.shot == camera.shot && actual.pose.eye == camera.pose.eye &&
                    actual.pose.forward == camera.pose.forward && actual.pose.roll == camera.pose.roll &&
                    timed.observer_history() == camera.observer_history(),
                "Practice observer diverged from the direct camera");
        require(timed.sound_phase() == phase, "Practice sound clock did not count exactly one call per dispatch");
    };
    const auto tick = [&] { phase = (phase + 1) % RideAudioClock::calls_per_dispatch; };
    const auto attempt = [&](unsigned ticks, bool wrap) {
        for (unsigned i = 0; i < ticks; ++i) {
            if (wrap && i + 1 == ticks) {
                const auto before = timed.observer_pose();
                const auto history = timed.observer_history();
                const auto head = camera.cameras.size();
                require(camera.head && !camera.shot, "Expected a live rider camera before review");
                timed.select_club_view(head);
                require(timed.observer_pose().eye == before.eye && timed.observer_pose().forward == before.forward &&
                            timed.observer_history() == history, "A view command prematurely stepped the observer");
                camera.change_view(head);
            }
            timed.step({});
            camera.follow(ride);
            tick();
        }
        compare();
        const auto& recording = ride.review();
        require(recording.path.points.size() == ticks && !timed.observer_history().samples.empty(),
                "Practice review needs a fresh capture and warm rider history");
        ReviewActor actor(recording.path);
        auto& sampler = ride.sampler();
        sampler.begin_review(recording.poses);
        const auto live = camera.pose;
        const auto history = camera.observer_history();
        auto seed = timed.random_state();
        auto expected = *timed.snow();
        camera.start_review(actor.frame(), sampler);
        require(camera.shot == CourseShot::Spectator, "Practice course lacks a spectator camera");
        timed.begin_club_review();
        const auto check_reset = [&] {
            const auto& pose = timed.observer_pose();
            require(timed.observer().shot == CourseShot::Spectator && pose.eye == glm::vec3(0) &&
                        pose.forward == live.forward && pose.roll == live.roll && timed.sound_phase() == phase &&
                        timed.observer_history() == history,
                    "Practice advanced the spectator or discarded the displayed basis on entry");
            check_review_snow(timed, expected, seed);
        };
        check_reset();
        if (wrap) {
            // The trigger's live cycle belongs to the reset Paint, not the spectator rail.
            for (unsigned cycles : {1u, 0u}) {
                expected.paint_race(glm::vec3(0), live.forward, cycles, seed);
                timed.paint_club_review(cycles, 1.f);
                check_reset();
            }
        }
        const auto toggle = [&] {
            require(camera.toggle_review_view(actor.frame(), sampler), "Practice course lacks a spectator camera");
            timed.toggle_club_view(actor.frame(), sampler);
            compare();
        };
        const auto dispatch = [&](float rate, ReviewViewStep step = {}) {
            const RecoveryView view{camera.pose.eye, camera.pose.forward, camera.cone_depth};
            const auto result = actor.step(rate, view, camera.first_person(), true);
            step.rewind = result == ReviewStep::rewind;
            if (step.rewind) {
                actor.reset();
                actor.step(0, view, camera.first_person(), true);
            }
            camera.follow_review(actor.frame(), sampler, step);
            timed.follow_club_review(actor.frame(), sampler, step);
            tick();
            compare();
            timed.paint_club_review(2, result == ReviewStep::stop ? 0.f : rate);
            compare();
            return result;
        };

        auto frozen = timed.observer_history();
        if (!wrap) {
            // A full host batch can still have 19 replay dispatches after the trigger.
            for (unsigned i = 0; i < 19; ++i) {
                const auto& pose = timed.observer_pose();
                const RecoveryView view{pose.eye, pose.forward, camera.cone_depth};
                require(actor.step(1, view, false, true) == ReviewStep::advanced,
                        "Practice stopped before the first batched Paint");
                camera.follow_review(actor.frame(), sampler);
                timed.follow_club_review(actor.frame(), sampler);
                tick();
                compare();
            }
            check_review_snow(timed, expected, seed);
            expected.paint_race(camera.pose.eye, camera.pose.forward, 20, seed);
            timed.paint_club_review(20, 1.f);
            check_review_snow(timed, expected, seed);
            require(timed.observer_history() == frozen, "Spectator batch sampled rider velocity");
            actor.reset();
            camera.start_review(actor.frame(), sampler);
            timed.begin_club_review();
            check_review_snow(timed, expected, seed);
        }
        dispatch(0);
        require(timed.observer_history() == frozen, "Paused spectator review sampled rider velocity");
        if (wrap) {
            toggle();
            const auto initial = camera.selected;
            const bool farther = camera.step_view(false) != initial;
            const auto next = camera.step_view(!farther);
            dispatch(1, {.nearer = !farther, .farther = farther});
            require(next != initial && camera.active == next && timed.observer().active == next,
                    "Practice rider view did not move to the requested adjacent camera");
            require(!camera.shot && timed.observer_history() != frozen, "Rider review failed to sample velocity");
            frozen = timed.observer_history();
            toggle();
            // G 1009eb60 rewinds on an even final index. An odd final
            // index still selects the preceding segment at weight one.
            const auto last = recording.path.points.size() - 1;
            const auto boundary = last + last % 2;
            for (std::size_t cursor = 2; cursor < boundary; ++cursor)
                require(dispatch(1) == ReviewStep::advanced && actor.frame().cursor == float(cursor),
                        "Practice did not advance to the last playable segment");
            require(dispatch(1) == ReviewStep::rewind && actor.frame().cursor == 0,
                    "Practice did not rewind at the recording boundary");
        }
        dispatch(1);
        dispatch(-.5f);
        if (!wrap)
            require(dispatch(-1) == ReviewStep::stop && actor.frame().cursor == 0,
                    "Reverse overshoot did not stop Practice at the first sample");
        require(camera.shot == CourseShot::Spectator && timed.observer_history() == frozen &&
                    ride.frame().tick == ticks, "Spectator playback advanced the live rider or its velocity history");
        sampler.end_review();
    };

    attempt(459, true); // Warm rider history and distinct nonzero phases at F5 and Skip.
    timed.restart_practice(game, character, timed.sound_phase());
    camera.reset_observer();
    compare();
    require(!timed.observer().shot && ride.frame().tick == 0 && ride.review().path.points.empty(),
            "F5 retained a spectator shot or the previous Practice recording");
    attempt(practice_ticks, false);
    const auto exit_seed = timed.random_state();
    ClubStage stage(ride, timed);
    require(stage.shuffle_seed == exit_seed && stage.forward == camera.pose.forward &&
                stage.phase == phase && stage.observer == camera.observer_history(),
            "Practice capture lost the spectator direction, phase or rider history");
    ClubHandoff handoff;
    handoff.published(game, profile, session, std::make_unique<ClubStage>(std::move(stage)));
    const auto previous = session.revision;
    save_championship(profile, session);
    handoff.saved(previous, session);
    auto retained = handoff.consume_practice(game, profile, load_championship(profile));
    require(retained && retained->track == ride.retain_track() && retained->snow &&
                retained->shuffle_seed == exit_seed && retained->forward == camera.pose.forward &&
                !handoff.consume_practice(game, profile, session),
            "Club Save lost the reviewed Practice scene or allowed it to be taken twice");
    const auto draw = retained->draw(session.seed);
    require(draw.sound_phase == phase && draw.observer == camera.observer_history(),
            "Practice did not carry its reviewed observer into Skip");

    const auto publish = [&] {
        handoff.published(game, profile, session, std::make_unique<ClubStage>(ride, timed));
    };
    const auto reject = [&](const fs::path& directory, const Championship& other, const char* message) {
        publish();
        require(!handoff.consume_practice(game, directory, other) &&
                    !handoff.consume_practice(game, profile, session), message);
    };
    auto changed = session;
    ++changed.seed;
    reject(profile, changed, "Practice survived a seed change");
    changed = session;
    ++changed.career.completed[0];
    reject(profile, changed, "Practice survived a course change");
    changed = session;
    changed.lighting = "day";
    reject(profile, changed, "Practice survived a lighting change");
    reject(profile.parent_path() / "other", session, "Practice crossed profile directories");

    publish();
    require(!handoff.consume(game, profile, session) && !handoff.consume_practice(game, profile, session),
            "Race accepted or preserved an unqualified Practice stage");
    publish();
    auto grid = session;
    grid.skip_qualification(game);
    handoff.skipped(session, grid);
    require(!handoff.consume_practice(game, profile, grid) && !handoff.consume(game, profile, grid),
            "Practice accepted or preserved a stage transferred to Skip");

    publish();
    auto external = load_championship(profile);
    save_championship(profile, external);
    require(!handoff.consume_practice(game, profile, external) && !handoff.consume_practice(game, profile, session),
            "An external Save retained Practice");
}

void check_club_reentry(const Installation& game, Championship player, const fs::path& profile,
                        bool time, bool matching) {
    auto next = player;
    const auto lighting = next.draw_lighting(time ? Championship::LightingDraw::Qualification
                                                 : Championship::LightingDraw::Downhill);
    player.lighting = matching ? lighting : lighting == "night" ? "day" : "night";
    save_championship(profile, player);
    const auto course = player.course();
    const auto character = career_character(player.career.human);
    const auto board = career_board(player.career.human);
    std::optional<SnowField> snow;
    LiveRide ride(game, course, character, board, player.lighting, false, RaceDistance::Full, false,
                  RideLoad{cold_clock, &snow, true});
    JudgedRide clock(game, ride, course, character, std::move(snow), 2);
    for (unsigned i = 0; i < practice_ticks; ++i) clock.step({});
    ClubHandoff handoff;
    handoff.published(game, profile, player, std::make_unique<ClubStage>(ride, clock));

    ViewOptions options;
    options.weather.clear();
    options.simulate_only = true;
    options.sample = race_ticks;
    const auto report = run_career(game, profile, time ? "time" : "practice", options, {}, &handoff);
    const auto saved = load_championship(profile);
    require(saved.lighting == lighting && report.at("ride").at("tick") == race_ticks,
            "New Club launch reused elapsed time or skipped its lighting draw");
    if (!time) {
        const auto stage = handoff.consume_practice(game, profile, saved);
        require(stage && (stage->track == ride.retain_track()) == matching,
                "Practice did not select the course by lighting");
        if (matching) require(stage->phase == (clock.sound_phase() + race_ticks) % 6,
                              "Warm Practice lost its sound phase");
    }
    auto cold = player;
    cold.revision = 0;
    const auto cold_profile = profile.string() + "-cold";
    save_championship(cold_profile, cold);
    ViewOptions fresh;
    fresh.weather.clear();
    fresh.simulate_only = true;
    fresh.sample = race_ticks;
    run_career(game, cold_profile, time ? "time" : "practice", fresh);
    require((saved.seed != load_championship(cold_profile).seed) == matching,
            "Only a matching Club re-entry should bypass the cold placement seed");
}

void check_practice_handoff(const Installation& game, Championship initial, const fs::path& directory) {
    fs::create_directory(directory);
    initial.fixed_clock = cold_clock;
    check_practice_review(game, initial, directory / "review");
    check_club_reentry(game, initial, directory / "practice-warm", false, true);
    check_club_reentry(game, initial, directory / "practice-cold", false, false);
    check_club_reentry(game, initial, directory / "time-warm", true, true);
    check_club_reentry(game, initial, directory / "time-cold", true, false);
    const auto tape = directory / "practice.jsonl";
    enum class Launch { live, stale, recorded, replayed };
    const auto check = [&](Launch launch, const fs::path& profile) {
        auto session = initial;
        session.revision = 0;
        save_championship(profile, session);
        ClubHandoff handoff;
        ViewOptions options;
        options.weather.clear();
        options.simulate_only = true;
        options.sample = practice_ticks;
        if (launch == Launch::recorded) options.record_ride = tape;
        if (launch == Launch::replayed) options.ride_script = tape;
        const auto phase = ride_sound_phase();
        const auto practice = run_career(game, profile, "practice", options, {}, &handoff);
        const auto previous = load_championship(profile);
        require(previous.revision == session.revision + 1 && !previous.qualifier &&
                    practice.at("ride").at("tick") == practice_ticks &&
                    practice.at("ride").at("weather") == previous.lighting &&
                    practice.at("ride").at("practice_seed") == previous.seed,
                "Practice did not leave an unqualified generation at the requested tick");
        auto next = previous;
        next.skip_qualification(game);
        save_championship(profile, next);
        handoff.skipped(previous, next);
        if (launch == Launch::stale) save_championship(profile, next);

        const auto race = [&](ClubHandoff* pending, bool warm) {
            ViewOptions start;
            start.weather.clear();
            start.simulate_only = true;
            start.sample = race_ticks;
            auto report = run_career(game, profile, "race", start, {}, pending);
            auto& ride = report.at("ride");
            const auto saved = load_championship(profile);
            require(ride.at("tick") == race_ticks && ride.at("weather") == previous.lighting &&
                        !report.contains("round") && saved.revision == next.revision &&
                        saved.qualifier == Qualifier::Skip && saved.cold_race && !saved.qualifying_placement &&
                        saved.seed == next.seed && saved.grid.order == next.grid.order &&
                        saved.summary() == next.summary(),
                    "An unfinished race changed the saved Skip grid, clock or draw");
            require(ride.contains("retained_practice") == warm,
                    "Practice survived outside its single supported launch or was lost before racing");
            json result;
            result["field"] = std::move(ride.at("field"));
            if (warm) result["retained_practice"] = std::move(ride.at("retained_practice"));
            return result;
        };
        const bool warm = launch == Launch::live;
        const auto first = race(&handoff, warm);
        const auto cold = race(nullptr, false);
        if (warm) {
            const auto expected = practice_field(game, previous, next, phase);
            if (first != expected)
                throw std::runtime_error("Retained field differs from Practice: " + json::diff(expected, first).dump());
            require(race(&handoff, false) == cold, "Retry reused the consumed Practice course");
        } else {
            require(first == cold, "An unsupported Practice changed the cold race field");
        }
    };
    check(Launch::live, directory / "live");
    check(Launch::stale, directory / "stale");
    check(Launch::recorded, directory / "recorded");
    check(Launch::replayed, directory / "replayed");
}

void check_time_handoff(const Installation& game, Championship session, const fs::path& profile, bool skip) {
    session.fixed_clock = cold_clock;
    save_championship(profile, session);
    session.recover_unlocks(game);
    session.draw_lighting(Championship::LightingDraw::Qualification);
    if (!skip) session.lighting = "night";
    const auto course = session.course();
    const auto character = career_character(session.career.human);
    const auto board = career_board(session.career.human);
    std::optional<SnowField> origin;
    LiveRide rider(game, course, character, board, session.lighting, false, RaceDistance::FirstCheckpoint,
                   false, RideLoad{session.load_clock(), &origin});
    if (!skip) rider.enable_review();
    JudgedRide timed(game, rider, course, character, std::move(origin), ride_sound_phase());
    timed.retain_club_course();
    if (skip) {
        // Skip from the moving qualifier, not the Club's cold Skip command.
        for (unsigned i = 0; i < practice_ticks; ++i) timed.step({});
        session.seed = timed.random_state();
        session.qualify_for_race(game, Qualifier::Skip, {});
        session.qualifying_observer = timed.observer_history();
    } else {
        const auto line = read_trajectory(game.require(course_content_directory(course) + "replays/replay_0.dat"));
        DiagnosticPilot pilot(line);
        const auto& frame = rider.frame();
        while (!frame.terminal() && frame.tick < 22000) {
            const auto command = pilot.steer(frame.tick, frame);
            timed.step(command.keys, command.recover);
        }
        require(frame.phase == RacePhase::finished, "Club Time did not reach the qualifying split");
        require(timed.snow(), "Time review fixture needs active snowfall");
        FinishRunout wait;
        std::optional<SnowField> expected;
        while (!timed.replay_due() && timed.runout_ticks() < 2000) {
            wait.painted(SimulationFrame{0, 0, 1, 1, {}});
            if (wait.replay_due()) expected.emplace(*timed.snow());
            timed.step({});
        }
        require(timed.replay_due() && expected, "Club Time never admitted the results review");
        check_review_snow(timed, *expected, timed.random_state());
        session.seed = timed.random_state();
        JudgedEvent judged{session, Discipline::Downhill, true};
        judged.judge(game, {.seconds = timed.posted_split(), .finished = true,
                            .finish_seconds = time_attack_seconds(frame.elapsed)});
        session.qualifying_observer = timed.observer_history();
        timed.finish_judging(session.seed);
        json result;
        judged.settle(result);
        require(result.at("results").size() == 6 && session.qualifier == Qualifier::Time,
                "Club Time did not judge the whole downhill field");

        // The saved grid stops at judgment. A rider-view dispatch and Paint
        // change the live observer and weather before the Race button.
        const auto& recording = rider.review();
        ReviewActor actor(recording.path);
        auto& sampler = rider.sampler();
        sampler.begin_review(recording.poses);
        const auto live = timed.observer_pose();
        const auto phase = timed.sound_phase();
        auto seed = session.seed;
        timed.begin_club_review();
        check_review_snow(timed, *expected, seed);
        expected->paint_race(glm::vec3(0), live.forward, 1, seed);
        timed.paint_club_review(1, 1.f);
        check_review_snow(timed, *expected, seed);
        require(timed.observer_pose().eye == glm::vec3(0) && timed.observer_pose().forward == live.forward &&
                    timed.observer_history() == session.qualifying_observer && timed.sound_phase() == phase,
                "Time reset sampled a replay dispatch before the first Paint");
        if (timed.observer().shot) timed.toggle_club_view(actor.frame(), sampler);
        const auto& camera = timed.observer();
        require(!camera.shot && camera.pose.eye == glm::vec3(0) && camera.pose.forward == live.forward &&
                    timed.observer_history() == session.qualifying_observer,
                "Time rider selection published a preview before the first dispatch");
        const RecoveryView view{camera.pose.eye, camera.pose.forward, camera.cone_depth};
        require(actor.step(1, view, camera.first_person(), true) == ReviewStep::advanced,
                "Time review failed to advance");
        timed.follow_club_review(actor.frame(), sampler);
        expected->paint_race(camera.pose.eye, camera.pose.forward, 1, seed);
        timed.paint_club_review(1, 1);
        check_review_snow(timed, *expected, seed);
        sampler.end_review();
        require(timed.sound_phase() == (phase + 1) % RideAudioClock::calls_per_dispatch &&
                    timed.observer_history() != session.qualifying_observer,
                "Time review did not advance past the saved observer");
    }
    session.qualifying_placement = rider.placement_seed();
    save_championship(profile, session);
    const auto saved = load_championship(profile);
    require(!saved.cold_race && saved.qualifier == (skip ? Qualifier::Skip : Qualifier::Time) &&
                saved.grid.order == session.grid.order && saved.grid.order.size() == 6 &&
                saved.qualifying_placement == rider.placement_seed() &&
                saved.qualifying_observer == session.qualifying_observer && saved.seed == session.seed,
            "Time launch lost the placed course, grid or saved observer");

    auto stage = std::make_unique<ClubStage>(rider, timed);
    require(stage->track == rider.retain_track() && stage->forward == timed.observer_pose().forward &&
                stage->observer == timed.observer_history() && stage->phase == timed.sound_phase() &&
                stage->shuffle_seed == timed.random_state(),
            "Club lost the live Time course, direction, observer, phase or draw");
    // G 10140920 / 10140880 reshuffles both playlists from the live
    // stream. Rebuild the placed course independently of the retained track.
    auto seed = timed.random_state();
    const auto music = timed.take_music();
    for (const auto& song : music.songs) {
        if (song.halfpipe) career_random(seed);
        if (song.tracks) career_random(seed);
    }
    auto snow = stage->snow;
    LiveRide human(game, course, character, board, saved.lighting, false, RaceDistance::Full, false,
                   RideLoad{*saved.qualifying_placement});
    RaceField field(game, saved, human, RaceDraw{seed, 0, timed.observer_history(), timed.sound_phase()}, &snow);
    field.paint_launch_snow(timed.observer_pose().forward);
    for (unsigned i = 0; i < race_ticks; ++i) field.step({}, false);

    ClubHandoff handoff;
    handoff.published(game, profile, session, std::make_unique<ClubStage>(rider, timed));
    require(!handoff.consume_practice(game, profile, saved) && !handoff.consume(game, profile, saved),
            "Practice accepted or preserved a qualified Time stage");
    handoff.published(game, profile, session, std::move(stage));
    const auto race = [&](ClubHandoff* pending, bool retained) {
        ViewOptions options;
        options.weather.clear();
        options.simulate_only = true;
        options.sample = race_ticks;
        auto report = run_career(game, profile, "race", options, {}, pending);
        auto& ride = report.at("ride");
        const auto after = load_championship(profile);
        require(ride.at("tick") == race_ticks && ride.at("weather") == saved.lighting &&
                    !report.contains("round") && after.revision == saved.revision && after.seed == saved.seed &&
                    after.summary() == saved.summary() && after.qualifying_observer == saved.qualifying_observer &&
                    after.qualifying_placement == saved.qualifying_placement,
                "An unfinished race changed the saved Time launch");
        require(!ride.contains("retained_practice") && ride.contains("retained_time") == retained,
                "Time handoff was lost, reused or treated as Practice");
        if (retained)
            require(ride.at("retained_time").at("seed") == field.random_state() &&
                        ride.at("retained_time").at("sound_phase") == field.sound_phase() &&
                        ride.at("field") == field.report(),
                    "Retained Time race diverged from the live course stream and grid");
        return std::move(ride.at("field"));
    };
    race(&handoff, true);
    const auto retry = race(&handoff, false);
    require(retry == race(nullptr, false), "Retry did not return to the saved Time grid");
}

void check_practice(const Installation& game, Championship initial, const Championship& qualified,
                    const fs::path& directory) {
    fs::create_directory(directory);
    initial.fixed_clock = cold_clock;
    const auto& human = initial.career.human;
    RideIdentity identity{game_edition(game), initial.course(), career_character(human), career_board(human), "night"};
    Event event{"practice", identity.course, "championship_practice", {}, 0, false};
    const auto at_marker = [](const Run& run, const RideSpawn& marker) {
        const auto& start = run.report.at("ride");
        const auto& position = start.at("position");
        return start.at("tick") == 0 && position.at(0) == marker.position.x && position.at(2) == marker.position.z;
    };

    // A v15 tape has no mode or launch draw. It keeps the old solo start
    // and consumes only the host's lighting draw from the profile stream.
    const auto legacy = directory / "solo.jsonl";
    RideRecorder(legacy, identity).finish();
    std::ifstream solo_file(legacy);
    std::string solo_header;
    std::getline(solo_file, solo_header);
    const auto old_metadata = json::parse(solo_header);
    require(old_metadata.at("simulation_version") == 15 && !old_metadata.contains(event.tape_mode) &&
                !old_metadata.contains("qualifier_load_seed"), "Legacy practice fixture is not an untagged solo tape");
    auto lighting = initial;
    lighting.draw_lighting(Championship::LightingDraw::Downhill);
    const auto old = ride(game, initial, event, directory / "old", legacy);
    const auto solo = read_solo_spawn(game, identity.course);
    require(at_marker(old, solo) && old.saved.seed == lighting.seed && old.saved.lighting == lighting.lighting,
            "Legacy practice lost the solo marker or replaced the profile stream");
    const auto grid = read_race_spawns(game, identity.course, 1).front();
    const auto fresh = ride(game, initial, event, directory / "fresh", {});
    require(at_marker(fresh, grid) && !at_marker(fresh, solo), "Practice did not advance to the first CPU marker");

    // Follow the installed line with actual controls. Hold steering into the
    // automatic turn, then release it while the crossing report stays frozen.
    event.limit = 22000;
    const auto fixture = directory / "pilot.jsonl";
    const auto phase = ride_sound_phase();
    identity.championship_practice = true;
    identity.qualifier_draw = QualifierDraw{cold_clock, phase, 0};
    RideRecorder recorder(fixture, identity);
    const auto line = read_trajectory(game.require(course_content_directory(identity.course) + "replays/replay_0.dat"));
    DiagnosticPilot pilot(line);
    std::optional<SnowField> origin;
    LiveRide rider(game, identity.course, identity.player, identity.board, identity.weather, false,
                   RaceDistance::Full, false, RideLoad{cold_clock, &origin, true});
    JudgedRide practice(game, rider, identity.course, identity.player, std::move(origin), phase);
    const auto& frame = rider.frame();
    while (!frame.terminal() && frame.tick < event.limit) {
        const auto command = pilot.steer(frame.tick, frame);
        recorder.record(command.tick, command.keys, command.recover);
        practice.step(command.keys, command.recover);
    }
    require(frame.phase == RacePhase::finished, "The practice pilot missed the downhill finish");
    const unsigned release = frame.tick + 2;
    practice.project_runout([&](RideActions& keys, bool& recover) {
        keys.left = rider.scene_tick() < release;
        recorder.record(rider.scene_tick(), keys, recover);
    });
    recorder.finish(practice.runout_ticks());
    std::ifstream file(fixture);
    std::string header;
    std::getline(file, header);
    const std::string commands{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    const auto inputs = directory / "controls.jsonl";
    const auto tape = directory / "practice.jsonl";
    write_new(inputs, commands);
    const auto recorded = ride(game, initial, event, directory / "recorded", inputs, tape);
    require(recorded.report.at("ride").at("phase") == "finished" && recorded.saved.seed == practice.random_state(),
            "Practice did not save the unjudged stream after the complete ride-out");
    std::ifstream capture(tape);
    const auto metadata = recording_header(capture, event, recorded);
    require(metadata.at("qualifier_sound_phase") == phase &&
                metadata.at("qualifier_runout_ticks") == practice.runout_ticks(),
            "Practice lost the launch sound phase or ride-out duration");
    std::string row;
    json last;
    while (std::getline(capture, row)) last = json::parse(row);
    require(last.at("tick") == release && last.at("keys").empty(), "Practice dropped the held steering release");

    initial.fixed_clock = other_clock;
    const auto replayed = ride(game, initial, event, directory / "replayed", tape);
    same_judgment(recorded, replayed, "v42 playback changed the crossing or saved draw stream");
    const auto pending = ride(game, qualified, event, directory / "qualified", tape);
    auto launch = qualified;
    launch.draw_lighting(Championship::LightingDraw::Downhill);
    require(pending.report.at("ride") == recorded.report.at("ride") && pending.saved.seed == launch.seed &&
                pending.saved.lighting == launch.lighting,
            "Practice replaced the qualified race stream or changed playback");
}

void check_time(const Installation& game, Championship initial, const fs::path& directory) {
    constexpr Event event{"time", "data/levels/alpine/tracks/easy/resource_config.txt", "time_qualifier", {}, 22000, true};
    fs::create_directory(directory);
    initial.fixed_clock = cold_clock;
    const auto legacy = directory / "legacy.jsonl";
    make_time_fixture(game, initial, event, legacy);
    std::ifstream fixture(legacy);
    std::string line;
    std::getline(fixture, line);
    const auto header = json::parse(line);
    const auto tick = header.at("ticks").get<unsigned>();
    require(header.at("simulation_version") == 31 && header.at("qualifier_runout_ticks") > 0,
            "Legacy Time fixture did not separate the projected wait");
    const std::string approach{std::istreambuf_iterator<char>(fixture), std::istreambuf_iterator<char>()};
    const auto neutral = directory / "release.jsonl";
    write_new(neutral, approach + json{{"tick", tick}, {"keys", json::array()}}.dump() + '\n');
    const auto released = ride(game, initial, event, directory / "released", neutral);
    require(released.report.at("ride").at("tick") == tick, "Held steering displaced the qualifying crossing");
    const auto old = ride(game, initial, event, directory / "old", legacy);
    same_judgment(released, old, "v31 applied the held crossing control during the neutral wait");

    const auto held = directory / "held.jsonl";
    // The automatic finish turn overrides steering. Observe the raw input edge,
    // not a change of direction that the rider may never make.
    const json release{{"tick", tick + 1}, {"keys", json::array()}};
    const auto held_tape = directory / "held-tape.jsonl";
    write_new(held, approach + release.dump() + '\n');
    const auto steered = ride(game, initial, event, directory / "steered", held, held_tape);
    require(steered.report.at("ride") == released.report.at("ride"), "Time ride-out displaced the split");
    std::ifstream held_file(held_tape);
    recording_header(held_file, event, steered);
    json last_held;
    while (std::getline(held_file, line)) last_held = json::parse(line);
    require(last_held == release, "Time ride-out lost the held steering release after the split");

    const auto inputs = directory / "controls.jsonl";
    const auto tape = directory / "ride.jsonl";
    const json recovery{{"tick", tick}, {"keys", {"recover"}}, {"stick", {23144, -18357}}};
    write_new(inputs, approach + recovery.dump() + '\n');
    const auto recorded = ride(game, initial, event, directory / "recorded", inputs, tape);
    require(recorded.report.at("ride") == released.report.at("ride") &&
                recorded.saved.qualifying_observer != released.saved.qualifying_observer,
            "Time runout recovery changed the crossing or left the observer at the neutral trajectory");
    std::ifstream file(tape);
    const auto current = recording_header(file, event, recorded);
    json last;
    while (std::getline(file, line)) last = json::parse(line);
    require(current.at("version") == 2 && last == recovery,
            "Time recording lost the first runout poll, repeated recovery or changed raw steering");
    initial.fixed_clock = other_clock;
    const auto replayed = ride(game, initial, event, directory / "replayed", tape);
    same_judgment(recorded, replayed, "v40 replay changed the split, observer, field or saved generation");
    check_practice(game, initial, recorded.saved, directory / "practice");
}

void check_local_ghost_hold(const Installation& game, const fs::path& directory) {
    const auto clean = game.require("data/levels/village/tracks/easy/replays/replay_0.dat");
    const auto stopped = directory / "stopped.dat";
    {
        // Preserve the strict V5 markers and the entire finish. Only the even
        // segment at sample 2000, before CP1, is unavailable to the live actor.
        std::ifstream source(clean, std::ios::binary);
        std::array<std::uint32_t, 6> header{};
        source.read(reinterpret_cast<char*>(header.data()), sizeof(header));
        require(source && header[0] == 5 && header[1] > 2000, "Expected a Village Easy V5 ghost");
        const auto samples = sizeof(header) + header[2] * header[3] + header[4] * header[5];
        std::ofstream copy(stopped, std::ios::binary);
        copy << source.seekg(0).rdbuf();
        copy.seekp(samples + 2000 * 109 + 44);
        constexpr std::array<char, 12> zero_xyz{};
        copy.write(zero_xyz.data(), zero_xyz.size());
        copy.close();
        require(bool(copy), "Could not prepare the local ghost hold");
    }

    ViewOptions options;
    options.course = "data/levels/village/tracks/easy/resource_config.txt";
    options.player = "data/characters/akiko/plrcnf.txt";
    options.board = "data/boards/board_1/boardcnf.txt";
    options.simulate_only = options.time_attack = true;
    options.sample = 9200; // The coasting player has crossed CP1 in both editions.
    options.record_book = directory / "records";
    options.local_comparisons = {clean, stopped};
    const auto report = play_course(game, options);
    const auto& control = report.at("ghosts").at(0);
    const auto& held = report.at("ghosts").at(1);
    require(control.at("finish_tick") > 0 && control.at("player_minus_ghost_centiseconds").at(0).is_number(),
            "The intact local ghost did not supply a CP1 comparison and finish");
    const auto missing = json::array({nullptr, nullptr, nullptr});
    require(held.at("sample").is_null() && held.at("finish_tick").is_null() &&
                held.at("results") == missing && held.at("player_minus_ghost_centiseconds") == missing,
            "A stopped local ghost supplied splits or a finish from unplayed samples");
    require(!report.contains("entry") && !fs::exists(options.record_book),
            "Local ghost comparison published a record before the player finished");
}

void check_arcade_halfpipe(const Installation& game) {
    LiveRide rider(game, "data/levels/village/halfpipe/resource_config.txt",
                   "data/characters/akiko/plrcnf.txt", "data/boards/board_1/boardcnf.txt", "night");
    // Zero-based keyboard polls from the US Arcade run. Forward trails each steering edge by one poll.
    for (unsigned tick = 0; tick < 3095 && !rider.frame().terminal(); ++tick) {
        RideActions keys{};
        keys.right = tick >= 323 && tick < 402;
        keys.left = tick >= 943 && tick < 1005;
        keys.forward = (tick >= 324 && tick < 403) || (tick >= 944 && tick < 1006);
        keys.jump = (tick >= 459 && tick < 539) || (tick >= 1973 && tick < 2082);
        rider.step(keys);
        // The tracker creates a hit at takeoff and fills in alignment on the landing poll.
        if (tick == 614 || tick == 615 || tick == 2180 || tick == 2181) {
            const auto index = tick <= 615 ? 0u : 1u;
            const bool landed = rider.report().at("hits").at(index).at("landing") != 0.f;
            require(landed == (tick == 615 || tick == 2181), "Arcade Halfpipe landing poll changed");
        }
    }
    const auto& frame = rider.frame();
    require(frame.tick == 3095 && frame.crossed_finish() && frame.score,
            "Arcade Halfpipe did not reach judging on poll 3095");
    const auto report = rider.report();
    const auto& hits = report.at("hits");
    require(hits.size() == 2, "Arcade Halfpipe expected two wall hits");
    const auto& first = hits.at(0);
    const auto& second = hits.at(1);
    require(first.at("side") == 1 && first.at("fell") == true && first.at("samples") == 73 &&
            first.at("half_turns") == -1 && first.at("height") == 0.93981284f && first.at("landing") == 0.9967956f,
            "Arcade Halfpipe fallen wall hit changed");
    require(second.at("side") == 2 && second.at("fell") == false && second.at("samples") == 96 &&
            second.at("half_turns") == 1 && second.at("height") == 1.925586f && second.at("landing") == 0.9274688f,
            "Arcade Halfpipe clean wall hit changed");
    const auto bits = [](float mark) { return std::bit_cast<std::uint32_t>(mark); };
    const auto& [amplitude, straight, rotation, technical] = frame.score->components;
    require(bits(amplitude) == 0x3f8e9e9e && bits(straight) == 0x3fc0f5c9 && bits(rotation) == 0 &&
            bits(technical) == 0x3f1a5e3a && bits(frame.score->total) == 0x404e61c2,
            "Arcade Halfpipe judge marks or total changed");
}

// Generate each historical tape with its own snow clock and unassisted physics.
// v41 changed the camera rate, but not the Halfpipe wall response.
void check_legacy_tricks(const Installation& game, Championship initial, const Event& event,
                         const fs::path& directory, const fs::path& inputs, bool unit_rate) {
    const auto& human = initial.career.human;
    RideIdentity identity{game_edition(game), std::string(event.course), career_character(human), career_board(human), "night"};
    identity.trick_qualifier = event.qualifying;
    identity.exhibition = !event.qualifying;
    identity.qualifier_draw = QualifierDraw{cold_clock, 0, 0, false, unit_rate};
    const auto commands = read_ride_script(inputs, identity);
    RideScriptCursor cursor(commands);
    const auto tape = directory / (unit_rate ? "unit-rate.jsonl" : "camera-rate.jsonl");
    RideRecorder recorder(tape, identity);
    std::optional<SnowField> origin;
    LiveRide rider(game, identity.course, identity.player, identity.board, identity.weather, false,
                   RaceDistance::Full, false, RideLoad{cold_clock, &origin});
    rider.configure_pipe_playback(PipePlayback::legacy);
    JudgedRide legacy(game, rider, identity.course, identity.player, std::move(origin), 0, 0, identity.exhibition, unit_rate);
    const auto poll = [&](RideActions& keys, bool& recover) {
        cursor.apply(rider.scene_tick(), keys, recover);
        recorder.record(rider.scene_tick(), keys, recover);
    };
    while (!rider.frame().terminal() && rider.frame().tick < event.limit) {
        RideActions keys{};
        bool recover = false;
        poll(keys, recover);
        legacy.step(keys, recover);
    }
    require(rider.frame().score.has_value(), "Legacy trick controls missed the judged crossing");
    const auto tick = rider.frame().tick;
    const auto position = rider.frame().position;
    legacy.project_runout(poll);
    recorder.finish(legacy.runout_ticks());
    std::ifstream file(tape);
    std::string header;
    std::getline(file, header);
    require(json::parse(header).at("simulation_version") == (unit_rate ? 39 : 41),
            "Legacy trick fixture used the wrong simulation version");
    const auto replayed = ride(game, initial, event, directory / (unit_rate ? "legacy-39" : "legacy-41"), tape);
    const auto& crossing = replayed.report.at("ride");
    require(crossing.at("tick") == tick && crossing.at("position") == json::array({position.x, position.y, position.z}),
            "Legacy trick playback changed the unassisted crossing");
    initial.seed = legacy.random_state();
    JudgedEvent judge{initial, event.qualifying ? Discipline::BigAir : Discipline::Halfpipe, event.qualifying};
    const auto& score = *rider.frame().score;
    judge.judge(game, {.score = score.total, .finished = true, .components = score.components});
    json expected;
    judge.settle(expected);
    require(replayed.saved.seed == initial.seed && replayed.report.at("results") == expected.at("results"),
            "Legacy trick playback changed the rival marks or saved stream");
}

void check_event(const Installation& game, Championship initial, const Event& event, const fs::path& directory) {
    const auto inputs = directory / "controls.jsonl";
    const auto tape = directory / "ride.jsonl";
    fs::create_directory(directory);
    write_new(inputs, event.inputs);
    initial.fixed_clock = cold_clock;
    const auto recorded = ride(game, initial, event, directory / "recorded", inputs, tape);
    std::ifstream file(tape);
    recording_header(file, event, recorded);

    // Fork the same opening generation with a different clock; the recorded load must win.
    initial.fixed_clock = other_clock;
    const auto replayed = ride(game, initial, event, directory / "replayed", tape);
    same_judgment(recorded, replayed, "Trick replay changed the score, field or saved generation");
    check_legacy_tricks(game, initial, event, directory, inputs, true);
    if (event.action == "pipe-event") check_legacy_tricks(game, initial, event, directory, inputs, false);

    const auto other_cold = ride(game, initial, event, directory / "fresh-clock", inputs);
    require(recorded.saved.seed != other_cold.saved.seed && rival_marks(recorded) != rival_marks(other_cold),
            "A fresh ride ignored the pinned cold load clock");

    if (event.qualifying) {
        check_runout(game, initial, event, directory, recorded);
        // These pre-launch seeds give the same weather draw modulo four. The cold
        // load must replace their otherwise different random streams before judgment.
        initial.fixed_clock = cold_clock;
        initial.seed = other_old_seed;
        const auto other_stale = ride(game, initial, event, directory / "stale-seed", inputs);
        same_judgment(recorded, other_stale, "Qualification judged from the stale session seed");
    }
}
} // namespace

int main(int argc, char** argv) try {
    if (argc != 2) {
        std::cerr << "Usage: test_judged_ride GAME_DIR\n";
        return 2;
    }
    const Installation game(argv[1]);
    check_arcade_halfpipe(game);
    const Workspace workspace(fs::temp_directory_path() / "boarder-judged-ride");
    check_local_ghost_hold(game, workspace.root);
    Championship initial;
    initial.career = start_indexed_career(game, "Judged ride test", initial.seed);
    initial.seed = old_seed;
    check_time(game, initial, workspace.root / "time");
    check_time_handoff(game, initial, workspace.root / "time-race", false);
    check_time_handoff(game, initial, workspace.root / "time-skip", true);
    check_practice_handoff(game, initial, workspace.root / "handoff");
    initial.career.completed[0] = 2; // Third downhill venue qualifies on Village Ramp.
    // Move into the Village Exhibition without changing the club sizes.
    constexpr auto pipe = std::size_t(Discipline::Halfpipe);
    std::swap(initial.career.human.standings[pipe], initial.career.opponents.back().standings[pipe]);

    // Village Ramp charge from ride_air.cpp and both Village Halfpipe wall approaches from halfpipe_probe.cpp.
    constexpr std::array events{
        Event{"air", "data/levels/village/ramp/resource_config.txt", "trick_qualifier", R"({"tick":564,"keys":["jump"]}
{"tick":639,"keys":[]}
)", 2700, true},
        Event{"pipe-event", "data/levels/village/halfpipe/resource_config.txt", "exhibition", R"({"tick":331,"keys":["right","forward"]}
{"tick":384,"keys":[]}
{"tick":440,"keys":["jump"]}
{"tick":515,"keys":[]}
{"tick":925,"keys":["jump"]}
{"tick":1000,"keys":[]}
)", 5000, false},
    };
    for (const auto& event : events) {
        try { check_event(game, initial, event, workspace.root / event.action); }
        catch (const std::exception& error) { throw std::runtime_error(std::string(event.action) + ": " + error.what()); }
    }
    std::cout << "Judged Ride: Practice, Time, Big Air qualification and Halfpipe Exhibition replayed with identical results and saves\n";
} catch (const std::exception& error) {
    std::cerr << "Judged Ride: " << error.what() << '\n';
    return 1;
}
