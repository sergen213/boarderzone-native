#include "live_ride.hpp"
#include "diagnostic_pilot.hpp"
#include "downhill.hpp"
#include "replay_director.hpp"
#include "ride_animation.hpp"
#include "rider_config.hpp"
#include "race_field.hpp"
#include "network_field.hpp"
#include "arcade.hpp"
#include "record_book.hpp"
#include "snapshot.hpp"
#include "ride_objects.hpp"
#include "ride_script.hpp"
#include "ride_metrics.hpp"
#include "route_recorder.hpp"
#include "review_recording.hpp"
#include "trajectory.hpp"
#include "simulation_clock.hpp"
#include "judged_ride.hpp"
#include "ride_announcer.hpp"
#include "trick_speech.hpp"
#include "workspace.hpp"
#include <algorithm>
#include <bit>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <random>
#include <stdexcept>

namespace {
using namespace boarder;
void require(bool ok, const char* message) {
    if (!ok) throw std::logic_error(message);
}

void commands() {
    struct Fixture {
        fs::path folder = fs::temp_directory_path() / ("boarderzone-input-" + std::to_string(std::random_device{}()));
        Fixture() { if (!fs::create_directory(folder)) throw std::runtime_error("Cannot create input fixture"); }
        ~Fixture() { std::error_code ec; fs::remove_all(folder, ec); }
    } fixture;
    const auto input = fixture.folder / "keys.jsonl";
    std::ofstream(input) << R"({"tick":0,"keys":["forward","left","cant"]}
{"tick":2,"keys":["recover"]}
{"tick":3,"keys":[]})";
    const RideIdentity identity{"Boarder Zone", "track", "rider", "board", "night"};
    const auto script = read_ride_script(input, identity);
    require(script.size() == 3 && script[0].keys.forward && script[0].keys.left && script[0].keys.cant &&
            script[1].recover && !script[1].keys.forward && !script[2].recover, "Each event replaces the complete key set");
    for (const auto& invalid : {R"({"tick":2,"keys":[]})", R"({"tick":1,"keys":[]})", R"({"tick":4,"keys":["turbo"]})"}) {
        std::ofstream(input) << "{\"tick\":2,\"keys\":[]}\n" << invalid;
        try { read_ride_script(input, identity); }
        catch (const std::runtime_error&) { continue; }
        throw std::logic_error("Duplicate, reversed or unknown ride event accepted");
    }
}

void sweep() {
    constexpr RideBasis identity{1,0,0,0,1,0,0,0,1};
    RideBody start{{}, {}, {}, identity, identity, .02f};
    auto end = start;
    end.position.z = 1;
    const RideTriangle wall{{{-2,-2,.75f}, {0,2,.75f}, {2,-2,.75f}}};
    const RideObject object{{0,0,.75f}, 3, {}, identity, 1, {&wall,1}};
    const auto previous = ride_hull(start, {{}, identity});
    const auto current = ride_hull(end, {end.position, identity});
    const auto hit = sweep_ride_objects(start, previous, end, current, {0,0,1}, {&object,1});
    require(hit && hit->fraction > .199f && hit->fraction < .201f && hit->normal.z < 0 &&
            hit->local_offset.z > .54f, "Front board corners must hit before the origin");
    require(!sweep_ride_objects(end, current, start, previous, {0,0,-1}, {&object,1}), "Back-facing wall blocked retreat");
}

void vibration_curve() {
    const auto neutral = ground_ride_vibration(13.25f, 0, 18467);
    const auto left = ground_ride_vibration(13.25f, -.4375f, 18467);
    const auto right = ground_ride_vibration(13.25f, .4375f, 18467);
    require(neutral.amplitude == .0808053464f && left.amplitude == .0981263667f &&
            right.amplitude == left.amplitude && right.frequency == 7.95000029f &&
            neutral.frequency == right.frequency && left.frequency == right.frequency,
            "Ground feedback lost random scaling, signed steering symmetry or speed frequency");
    const auto near_limit = ground_ride_vibration(62, .75f, 32767);
    const auto capped = ground_ride_vibration(63, .75f, 32767);
    require(near_limit.amplitude == .993683398f && capped.amplitude == 1 && capped.frequency == 37.8000031f,
            "The gain must be applied before capping amplitude, without capping frequency");
    for (const auto silent : {ground_ride_vibration(0, .75f, 32767), ground_ride_vibration(63, .75f, 0)})
        require(silent.amplitude == 0 && silent.frequency == 0, "Silent feedback returned a motor signal");
}

void measurement_edges() {
    RideMetrics metrics;
    metrics.resume({0, 0, 0});
    metrics.observe(301, {0,0,1}, 10, true, false, false, true);
    metrics.observe(302, {0,0,2}, 10, false, false, false, false);
    metrics.observe(303, {0,0,4}, 12, true, false, true, false);
    for (unsigned tick = 304; tick < 329; ++tick) metrics.observe(tick, {0,0,4.25f}, 0, true, false, true, false);
    metrics.observe(329, {0,0,5}, 12, false, false, false, false);
    metrics.resume({200,0,0});
    metrics.observe(330, {200,0,1}, 5, true, false, false, false);
    const auto data = metrics.report();
    require(data.at("distance_3d") == 6 && data.at("complete_flights") == 1, "Teleport counted as flight or travel");
    require(data.at("longest_jump").at("distance_xz") == 3 && data.at("longest_jump").at("landing_speed") == 12,
            "Jump landing or transfer missed");

    RideMetrics delayed;
    delayed.resume({0, 0, 0});
    delayed.observe(301, {0,0,1}, 10, true, false, false, false);
    delayed.observe(302, {0,0,2}, 10, false, false, false, false);
    delayed.observe(303, {0,0,3}, 10, false, false, false, false);
    delayed.observe(304, {0,0,4}, 11, false, false, false, true);
    require(delayed.report().at("longest_jump").is_null(), "An airborne impulse completed an unlanded jump");
    delayed.observe(305, {0,0,5}, 11, false, false, false, false);
    delayed.observe(306, {0,0,6}, 12, true, false, false, false);
    const auto delayed_report = delayed.report();
    const auto& jump = delayed_report.at("longest_jump");
    require(jump.is_object() && jump.at("takeoff_tick") == 302 && jump.at("landing_tick") == 306 &&
            jump.at("seconds") == .04, "Mid-flight transfer was lost or moved the takeoff tick");
    require(data.at("first_braking_stop").at("stopped_tick") == 304, "Stop included confirmation window");
    require(data.at("speed_thresholds")[2].at("seconds_from_release").is_null(), "Missing speed reported as zero");
}

void braking_measurement_edges() {
    RideMetrics metrics;
    metrics.resume({0, 0, 0});
    unsigned tick = 300;
    const auto sample = [&](float x, float speed, bool ground = true, bool brake = true) {
        metrics.observe(++tick, {x, 0, 0}, speed, ground, false, brake, false);
    };
    const auto stopped = [&] { return metrics.report().at("first_braking_stop"); };

    sample(0, 10, true, false);
    sample(1, 9);
    for (int i = 0; i < 24; ++i) sample(2, .5f);
    require(stopped().is_null(), "24 slow grounded ticks confirmed a stop");
    sample(2, .5f, false);
    sample(2, .5f);
    require(stopped().is_null(), "An airborne interruption completed a stop");

    sample(2, 10, true, false);
    const auto onset = tick + 1;
    sample(3, 9);
    for (int i = 0; i < 24; ++i) sample(4, .5f);
    require(stopped().is_null(), "24 slow ticks after a new brake request confirmed a stop");
    sample(4.25f, .5f);
    const auto stop = stopped();
    require(stop.at("brake_tick") == onset && stop.at("stopped_tick") == onset + 1 &&
                stop.at("confirmed_tick") == tick && stop.at("distance") == 2,
            "Stop ignored pre-step speed, or counted confirmation creep in the distance");
}

void schedules(LiveRide& ride) {
    using namespace std::chrono;
    constexpr std::array jitter{1ns, 9'999'998ns, 1ns, 3'400'000ns, 29'123'456ns, 750'000ns};
    std::vector<LiveFrame> reference;
    for (const int fps : {100, 30, 60, 90, 120, 144, 165, 240, 0}) {
        ride.restart();
        SimulationClock clock;
        nanoseconds previous{};
        for (int frame = 1; previous < 7s; ++frame) {
            const auto next = std::min(7'000'000'000ns, fps ? nanoseconds(1'000'000'000LL * frame / fps)
                                                               : previous + jitter[(frame - 1) % jitter.size()]);
            const auto batch = clock.advance(next - previous);
            previous = next;
            for (int j = 0; j < batch.dispatches; ++j) {
                const auto tick = ride.frame().tick;
                ride.step({.left = tick >= 400 && tick < 466, .forward = tick >= 340 && tick < 440,
                           .jump = tick >= 440 && tick < 500}, tick == 600);
                const auto& state = ride.frame();
                if (fps == 100) reference.push_back(state);
                else {
                    const auto& observed = reference.at(tick);
                    require(observed.position == state.position && observed.rotation == state.rotation &&
                            observed.velocity == state.velocity && observed.probe_heights == state.probe_heights &&
                            observed.display_y == state.display_y &&
                            observed.previous_display_position == state.previous_display_position &&
                            observed.elapsed == state.elapsed && observed.phase == state.phase &&
                            observed.animation_state == state.animation_state && observed.falling == state.falling,
                            "Presentation schedule changed native motion");
                }
            }
            // Exercise skinning and shared animation clip caches on paints,
            // including repeated paints without intervening simulation.
            if (fps != 100 && ride.frame().released) ride.pose();
        }
        require(ride.frame().tick == 700, "Lost simulation ticks");
    }
}

// Private playtest. A recorded line is a steering target only: the driver
// never writes the pose, progress, contacts or time. Save actual button changes
// so --play-course can repeat the run without any recording installed.
void finish_course(const Installation& game, std::string_view mode, const char* config, const char* output,
                   std::string_view line) {
    const bool event = mode == "--event";
    const bool qualify = mode == "--qualify";
    std::optional<Championship> session;
    if (mode == "--race" || qualify) session.emplace(load_championship(config));
    RideIdentity selection{game_edition(game), session ? session->course() : config,
        session ? career_character(session->career.human) : "data/characters/akiko/plrcnf.txt",
        session ? career_board(session->career.human) : "data/boards/board_1/boardcnf.txt", "night"};
    std::optional<std::uint32_t> load_seed;
    if (qualify) {
        // The private pilot needs a stable launch even for an unpinned profile.
        load_seed = session->fixed_clock.value_or(1);
        selection.time_qualifier = true;
        selection.qualifier_draw = QualifierDraw{*load_seed, 0, 0};
    } else if (session) load_seed = championship_load_seed(*session);
    std::optional<SnowField> origin;
    const RideLoad load{load_seed.value_or(session ? session->qualifying_placement.value_or(1) : 1),
                        load_seed ? &origin : nullptr};
    LiveRide ride(game, selection.course, selection.player, selection.board, selection.weather, false,
                  qualify ? RaceDistance::FirstCheckpoint : RaceDistance::Full, false, load);
    std::optional<JudgedRide> timed;
    if (qualify)
        timed.emplace(game, ride, selection.course, selection.player, std::move(origin),
                      selection.qualifier_draw->sound_phase);
    LobbyState lobby;
    std::optional<NetworkField> network;
    if (mode == "--network") {
        require(line == "0" || line == "1", "Select a network starting lane (0 or 1)");
        lobby = {{selection.edition, selection.course, selection.weather, 2, 1, 22000}, {}, unsigned(line.front() - '0')};
        for (int i = 0; i < 2; ++i)
            lobby.seats.push_back({{"Rider " + std::to_string(i), selection.player, selection.board}, true});
        network.emplace(game, lobby, ride);
        selection.network = {lobby.local_lane, unsigned(lobby.seats.size())};
        line = "guide";
    }
    std::optional<ArcadeRace> arcade;
    std::optional<RaceField> field;
    if (mode == "--race") {
        selection.championship_race = true;
        std::optional<RaceDraw> cold_draw;
        if (load_seed) {
            const ChampionshipMusic music{music_playlist(game, PlaylistUse::race), ride.seed_after_placement()};
            cold_draw = RaceDraw{.seed = music.route_seed(), .last_unranked = 0, .load_seed = load_seed};
        }
        field.emplace(game, *session, ride, std::move(cold_draw), load.origin);
        selection.race_draw = field->draw();
    }
    if (mode == "--arcade") {
        selection.arcade_seed = 1;
        arcade.emplace(arcade_race(game, config, selection.player, selection.board, *selection.arcade_seed));
        field.emplace(game, *arcade, ride);
        selection.race_draw = field->draw();
    }
    std::string reference = "guide";
    if (line != "guide") {
        require(line.size() == 1 && line[0] >= '0' && line[0] <= '4', "Select steering line 0–4 or guide");
        reference = "replay_" + std::string(line);
    }
    const auto path = read_trajectory(game.require(course_content_directory(selection.course) +
                                                   "replays/" + reference + ".dat"));
    DiagnosticPilot pilot(path), peer_pilot(path);
    if (!network && !field && !timed) selection.pipe_assist = ride.uses_halfpipe();
    RideRecorder recorder(output, selection);
    require(!ride.frame().released && ride.frame().phase == RacePhase::awaiting_start, "Expected countdown");
    bool started = false;
    for (unsigned tick = 0; tick < 22000 && !ride.frame().terminal(); ++tick) {
        const auto& frame = ride.frame();
        if (frame.released && frame.phase == RacePhase::running) started = true;
        const auto command = pilot.steer(tick, frame, event, field.has_value());
        const auto& keys = command.keys;
        const auto recover = command.recover;
        recorder.record(tick, keys, recover);
        if (network) {
            FieldTick input{tick};
            input.inputs[lobby.local_lane].keys = keys;
            input.inputs[lobby.local_lane].recover = recover;
            // Both recordings must come from the same interacting field.
            const auto other = 1 - lobby.local_lane;
            const auto& peer = network->rider(other).frame();
            if (!peer.terminal()) {
                const auto remote = peer_pilot.steer(tick, peer);
                input.inputs[other] = {remote.keys, remote.recover};
            }
            network->step(input);
        } else if (field) field->step(keys, recover);
        else if (timed) timed->step(keys, recover);
        else ride.step(keys, recover);
    }
    if (timed && ride.frame().crossed_finish()) {
        timed->project_runout([&](RideActions& keys, bool& recover) {
            recorder.record(ride.scene_tick(), keys, recover);
        });
    }
    recorder.finish(timed ? timed->runout_ticks() : 0);
    const auto completed = ride.report();
    std::cout << completed.dump() << std::endl;
    const auto& finish = ride.frame();
    require(started && finish.phase == RacePhase::finished && finish.results[0] > 0,
            "Expected release, start and a timed finish");
    if (event) require(finish.checkpoints == 0, "Trick events should have no checkpoints");
    else if (qualify) require(finish.results[0] == finish.elapsed && finish.results[1] == 0 &&
                              finish.results[2] == 0, "Time qualification ran past the first split");
    else require(finish.checkpoints == 2 && finish.results[1] > finish.results[0] &&
                 finish.results[2] > finish.results[1], "Expected both checkpoints and the finish in order");
    ride.step({.forward = true}, true);
    require(ride.report() == completed, "Finish did not freeze");
}

constexpr auto village_ramp = "data/levels/village/ramp/resource_config.txt";

void measured_day_jump(const Installation& game) {
    // US Village Air, Day. G 10084a14 sampled the actual Jump byte on
    // 601..664. Debugger pauses before those polls were not input edges.
    LiveRide ride(game, village_ramp, "data/characters/akiko/plrcnf.txt", "data/boards/board_1/boardcnf.txt", "day");
    const auto& frame = ride.frame();
    for (unsigned tick = 0; tick < 2400 && !frame.terminal(); ++tick) {
        ride.step({.jump = tick >= 601 && tick < 665});
        if (tick == 669) {
            // G 10084abe after the impulse: position and published velocity.
            require(frame.position == glm::vec3(std::bit_cast<float>(0x43a1aad3u), std::bit_cast<float>(0xc29a3063u),
                                                std::bit_cast<float>(0x437e42cau)) &&
                    ride.published_velocity() == glm::vec3(std::bit_cast<float>(0x3d7cfb9du),
                        std::bit_cast<float>(0x41924603u), std::bit_cast<float>(0x4190ad1cu)),
                    "Village Air takeoff drifted");
        }
    }
    const auto report = ride.report();
    const auto& hits = report.at("hits");
    require(hits.size() == 1 && hits[0].at("samples") == 78 && hits[0].at("height") == std::bit_cast<float>(0x401105b1u) &&
            hits[0].at("landing") == std::bit_cast<float>(0x3f7f544fu) && !hits[0].at("fell").get<bool>(),
            "Day jump differs from the observed takeoff and landing");
    require(frame.phase == RacePhase::finished && frame.score &&
            frame.score->components.front() == std::bit_cast<float>(0x3f5ae6c8u) &&
            frame.score->components.back() == std::bit_cast<float>(0x402c58e9u) &&
            frame.score->total == std::bit_cast<float>(0x4063129bu), "Village Air posted a different grade");
}

RideActions village_air_input(unsigned tick) { return {.jump = tick >= 564 && tick < 639}; }

struct AirFinishWitness {
    glm::vec3 gate;
    unsigned tick = 0;
};

AirFinishWitness village_air(const Installation& game) {
    LiveRide ride(game, village_ramp, "data/characters/akiko/plrcnf.txt", "data/boards/board_1/boardcnf.txt", "night");
    // US Arcade → Air: 301 countdown polls, then 1,892 movement steps.
    const auto& frame = ride.frame();
    LiveCamera camera(game, ride, course_content_directory(village_ramp), 4);
    bool switched_on_fall = false, returned = false;
    AirFinishWitness witness{};
    auto older = frame.position, previous = frame.position;
    for (unsigned tick = 0; tick < 2193; ++tick) {
        ride.step(village_air_input(tick));
        if (!witness.tick && ride.trick_caption() == "Air ") {
            // Place a north-facing finish between the two positions before
            // the accepted landing, not on the contact tick itself.
            require(older.z < previous.z, "Air landing fixture is no longer moving down the ramp");
            witness = {(older + previous) * .5f, frame.tick - 1};
        }
        older = previous;
        previous = frame.position;
        camera.follow(ride);
        if (tick == 800) {
            require(ride.trick_caption() == "Air ", "Ramp landing lost its HUD name");
            require(camera.first_person() && glm::distance(camera.pose.eye, frame.display_position()) < 1.5f &&
                    std::abs(glm::length(camera.pose.forward) - 1) < 1e-5f, "First person missed the moving rider");
        }
        if (frame.falling && !camera.shot) {
            require(!camera.first_person() && camera.active == 0 && camera.selected == 3,
                    "A fall did not use the safe camera while retaining the selection");
            switched_on_fall = true;
        } else if (switched_on_fall && camera.first_person()) returned = true;
        if (tick == 1442)
            require(frame.position == glm::vec3(327.043396f, -35.9619713f, 388.342072f) &&
                    frame.velocity == glm::vec3(.234985352f, .947189331f, -.0305175781f),
                    "Free endpoint reconstruction drifted during the ramp fall");
    }
    require(switched_on_fall && returned && camera.shot == CourseShot::Finish,
            "First person did not return after recovery or yield to the finish shot");
    require(frame.phase == RacePhase::finished && frame.tick == 2193 && frame.score &&
            frame.score->total == 3.49319768f && frame.position == glm::vec3(317.449402f, -5.57379198f, 478.85434f),
            "Village Air did not reproduce the original finish and 94-sample score");
    ride.ride_out({});
    require(frame.position == glm::vec3(317.435883f, -5.57590866f, 479.038818f) &&
            frame.tick == 2193 && frame.score->total == 3.49319768f,
            "Finish turn was late or changed the event clock or score");

    // Two other US runs miss the gate and change stance near the bottom.
    // Their cached helpers first affect probe heights on ticks 2573 and 2662.
    ride.restart();
    for (int tick = 0; tick < 3001; ++tick) {
        ride.step({.forward = tick >= 346 && tick < 399, .trick = tick >= 668,
                   .jump = tick >= 556 && tick < 631});
        if (tick == 2572)
            require(frame.probe_heights == BoardProbeHeights{.708658218f, .699267626f, .718048573f},
                    "Stance change rounded the transition speed before blending");
    }
    require(frame.position == glm::vec3(357.603973f, -5.64870739f, 450.095032f) &&
            frame.velocity == glm::vec3(.48828125f, .120401382f, .152587891f),
            "Stance change altered the missed-gate runout");

    ride.restart();
    for (int tick = 0; tick < 2691; ++tick) {
        ride.step({.left = tick >= 651 && tick < 710, .forward = tick >= 346 && tick < 403,
                   .trick = tick >= 652 && tick < 711, .jump = tick >= 566 && tick < 651});
        if (tick == 2661)
            require(frame.probe_heights == BoardProbeHeights{.812112391f, .825245321f, .798979521f},
                    "Return from reversed stance changed the probe heights");
    }
    require(frame.position == glm::vec3(357.569f, -5.68067884f, 448.928589f) &&
            frame.velocity == glm::vec3(.24671945f, .557911396f, .135214388f),
            "Return from reversed stance altered the missed-gate runout");
    return witness;
}

void add_air_marker(const Installation& original, const Workspace& overlay, std::string_view marker, glm::vec3 location) {
    const auto key = course_content_directory(village_ramp) + "object_data.txt";
    const auto objects = overlay.root / key;
    fs::create_directories(objects.parent_path());
    std::ifstream input(original.require(key), std::ios::binary);
    std::ofstream output(objects, std::ios::binary);
    output << input.rdbuf() << std::setprecision(9) << '\n' << marker << " { loc = {"
           << location.x << ',' << location.y << ',' << location.z << "}; };\n";
    require(bool(output), "Could not write the Air marker fixture");
}

bool big_air_verdict(const TrickSpeech& request) { return request.rule.starts_with("big_air_"); }

void air_runout(const char* directory, const Installation& original, AirFinishWitness witness) {
    require(witness.tick != 0, "The reference Air run never reached its first landing");
    Workspace overlay(fs::temp_directory_path() / "air-runout");
    add_air_marker(original, overlay, "Finish_Point", {witness.gate.x, 0, witness.gate.z});
    const Installation game(directory, {overlay.root});
    LiveRide ride(game, village_ramp, "data/characters/akiko/plrcnf.txt", "data/boards/board_1/boardcnf.txt", "night", true);
    const auto& frame = ride.frame();
    while (frame.tick < witness.tick && !frame.terminal()) ride.step(village_air_input(frame.tick));
    const auto finish = ride.report();
    require(frame.phase == RacePhase::finished && ride.scene_tick() == witness.tick && frame.airborne &&
            ride.trick_caption().empty() && finish.at("hits").at(0).at("landing") == 0 &&
            std::ranges::count_if(ride.speech(), big_air_verdict) == 1,
            "The gate did not post an airborne finish and its verdict");

    unsigned landings = 0;
    constexpr unsigned dispatches = 12;
    for (unsigned i = 0; i < dispatches; ++i) {
        ride.ride_out({});
        landings += unsigned(std::ranges::count_if(ride.speech(), [](const TrickSpeech& request) {
            return request.rule.starts_with("END_");
        }));
        require(std::ranges::none_of(ride.speech(), big_air_verdict), "Runout repeated the finish verdict");
    }
    const auto runout = ride.report();
    require(landings == 1 && ride.trick_caption() == "Air " && runout.at("hits").at(0).at("landing") > 0,
            "Landing after the gate did not publish one caption and speech request");
    require(frame.tick == witness.tick && ride.scene_tick() == witness.tick + dispatches &&
            runout.at("elapsed") == finish.at("elapsed") && runout.at("results") == finish.at("results") &&
            runout.at("score") == finish.at("score"), "Runout moved the result clock or changed the posted score");
    const auto recording = overlay.root / "air.dat";
    ride.save_replay(recording, "Akiko");
    require(read_replay_motion(recording).points.size() == witness.tick,
            "The recorded run included post-finish movement");

    // A career finish just before landing must spend the landing phrase
    // draws in either path without retroactively improving the score.
    constexpr auto player = "data/characters/akiko/plrcnf.txt";
    constexpr auto board = "data/boards/board_1/boardcnf.txt";
    const auto weather = [](const LiveRide& rider) {
        return SnowField(rider.terrain(), glm::vec3{12, 12, 12}, .03f, 32);
    };
    const auto project_air = [&](bool recover) {
        LiveRide visible(game, village_ramp, player, board, "night");
        LiveRide hidden(game, village_ramp, player, board, "night");
        JudgedRide live(game, visible, village_ramp, player, weather(visible), 0, dispatches);
        JudgedRide projected(game, hidden, village_ramp, player, weather(hidden), 0, dispatches);
        require(live.announcer() && projected.announcer() && visible.uses_simulated_voice(),
                "A career Air launch did not arm the simulated speakers");
        for (unsigned tick = 0; tick < witness.tick; ++tick) {
            live.step(village_air_input(tick));
            projected.step(village_air_input(tick));
        }
        const auto crossing = hidden.report();
        require(hidden.frame().crossed_finish() && hidden.frame().airborne && hidden.frame().score &&
                crossing.at("hits").at(0).at("landing") == 0 && visible.report() == crossing,
                "Judged Air runs disagreed at the airborne finish");
        const auto crossed_seed = projected.random_state();
        unsigned next_tick = witness.tick;
        projected.project_runout([&](RideActions&, bool& return_to_track) {
            require(hidden.scene_tick() == next_tick, "Runout did not poll controls in scene order");
            return_to_track = recover && next_tick == witness.tick;
            ++next_tick;
        });
        for (unsigned tick = 0; tick < dispatches; ++tick) live.step({}, recover && !tick);
        require(projected.replay_due() && live.replay_due() && next_tick == witness.tick + dispatches &&
                projected.random_state() == live.random_state() && live.random_state() != crossed_seed &&
                projected.announcer()->report() == live.announcer()->report(),
                "Projected Air did not advance the same speaker and course stream as live runout");
        const auto moved = visible.report();
        require(hidden.report() == crossing && hidden.scene_tick() == witness.tick &&
                moved.at("score") == crossing.at("score") && moved.at("manual_recoveries") == unsigned(recover),
                "Projected Air leaked a recovery or live runout revised the score");
        if (!recover)
            require(visible.trick_caption() == "Air " && moved.at("hits").at(0).at("landing") > 0 &&
                    live.announcer()->report().at("request_tick") > witness.tick,
                    "The pending landing did not reach the career speaker");
        const auto live_snow = live.take_snow(), projected_snow = projected.take_snow();
        require(live_snow && projected_snow && live_snow->center() == projected_snow->center() &&
                std::ranges::equal(live_snow->particles(), projected_snow->particles(),
                    [](const SnowParticle& a, const SnowParticle& b) {
                        return a.position == b.position && a.ground == b.ground;
                    }), "Projected Air lost the live runout snow box");
        return live.random_state();
    };
    const auto neutral = project_air(false);
    require(project_air(true) != neutral, "An immediate Air runout recovery reused the neutral draw stream");
}

void air_missed_checkpoint(const char* directory, const Installation& original) {
    Workspace overlay(fs::temp_directory_path() / "air-missed-checkpoint");
    add_air_marker(original, overlay, "Check_Point_1", {40, 0, 350});
    const Installation game(directory, {overlay.root});
    LiveRide ride(game, village_ramp, "data/characters/akiko/plrcnf.txt", "data/boards/board_1/boardcnf.txt", "night");
    const auto& frame = ride.frame();
    while (frame.tick < 2193 && !frame.terminal()) ride.step(village_air_input(frame.tick));
    require(frame.phase == RacePhase::missed_checkpoint && frame.checkpoints == 1 &&
            frame.results == std::array{0.f, 0.f, 0.f} && !eligible_race_time(ride.posted_times()),
            "Missing the Air checkpoint incorrectly qualified the clock");
    constexpr std::array components{1.02834988f, 0.f, 0.f, 2.4648478f};
    constexpr float total = 3.49319768f;
    require(frame.score && frame.score->components == components && frame.score->total == total,
            "The missed checkpoint changed the judged Air score");
    const auto finish = ride.report();
    require(finish.at("score").at("total").get<float>() == total,
            "The missed checkpoint hid the judged Air score");
    const auto speech = ride.speech();
    require(std::ranges::count_if(speech, big_air_verdict) == 1 &&
            std::ranges::any_of(speech, [](const TrickSpeech& request) { return request.rule == "big_air_failure"; }),
            "The low Air score should produce exactly one failure verdict at the finish");

    const auto crossing = ride.scene_tick();
    constexpr unsigned dispatches = 12;
    for (unsigned i = 0; i < dispatches; ++i) {
        ride.ride_out({});
        require(std::ranges::none_of(ride.speech(), big_air_verdict), "Runout repeated the finish verdict");
    }
    require(ride.scene_tick() == crossing + dispatches && frame.phase == RacePhase::missed_checkpoint &&
            ride.report().at("score") == finish.at("score"), "Runout changed the missed-gate Air score");

    const auto& records = overlay.root;
    Snapshot initial(records / (game_edition(game) + "-village_ramp_easy_high_scores"), 0);
    write_new(initial.saves() / "village_ramp_easy_high_scores.txt", "{}");
    initial.publish();
    RecordBook book(game, village_ramp, records);
    const auto entry = book.finish(ride, "Akiko", "night", false);
    require(entry.at("place") == 1 && book.scores().size() == 1 &&
            book.scores().front().components == components && book.scores().front().total() == total,
            "The missed checkpoint prevented the live Air score from ranking");
    const RecordBook reloaded(game, village_ramp, records);
    require(reloaded.scores().size() == 1 && reloaded.scores().front().rider == "Akiko" &&
            reloaded.scores().front().components == std::array{1.02835f, 0.f, 0.f, 2.46485f},
            "The missed checkpoint prevented the Air score from persisting");
}

void rider_contacts(const char* directory) {
    Workspace overlay(std::filesystem::temp_directory_path() / "close-grid");
    const auto folder = overlay.root / "data/levels/village/tracks/easy";
    std::filesystem::create_directories(folder);
    // Mode 6 starts the human at the second marker. Return to that marker
    // until the rival's staggered release so the two bodies meet head-on.
    std::ofstream(folder / "object_data.txt") <<
        "Player_Start_Location { loc={731,0,225.25}; };"
        "Player_Start_Location { loc={731,0,225}; };"
        "Start_Point { loc={731,0,230}; }; Finish_Point { loc={731,0,250}; };";
    const Installation game(directory, {overlay.root});
    Championship race;
    race.seed = 17;
    race.career.completed[0] = 2; // Village Easy
    race.career.human = {"Akiko", "Akiko", "Board_1"};
    race.career.opponents.push_back({"Keith", "Keith", "Board_2"});
    race.qualifier = Qualifier::Time;
    race.grid.order = {1, 0}; // Human qualified first, rival starts a second later.
    const auto& player = race.career.human;
    LiveRide human(game, race.course(), career_character(player), career_board(player), "night");
    RaceField field(game, race, human);
    glm::vec3 after{};
    for (int repeat = 0; repeat < 2; ++repeat) {
        if (repeat) field.restart(field.draw());
        const auto& rival = field.rider(1);
        require(rival.frame().seconds_to_release == human.frame().seconds_to_release + 1.f,
                "Championship rival lost the per-row start delay");
        const auto launch = rival.frame().velocity;
        for (int tick = 0; tick < 500 && !rival.frame().released; ++tick) {
            require(rival.frame().velocity == launch, "Contact before the opponent's release");
            field.step({}, human.frame().released);
        }
        require(rival.frame().released && rival.published_velocity() == glm::vec3(0) &&
                rival.frame().velocity.z > launch.z && human.frame().velocity.z < human.published_velocity().z,
                "First pair did not exchange momentum on the release tick");
        require(human.report().at("rider_contacts") == 1 && rival.report().at("rider_contacts") == 1,
                "One overlapping pair should hit once per side");
        field.step({}, false);
        if (repeat) require(human.frame().position == after, "Restart changed the post-contact path");
        after = human.frame().position;
    }
}

void overlapping_arcade_grid(const char* directory) {
    Workspace overlay(std::filesystem::temp_directory_path() / "overlapping-arcade-grid");
    const auto folder = overlay.root / "data/levels/village/tracks/easy";
    std::filesystem::create_directories(folder);
    std::ofstream(folder / "object_data.txt") <<
        "Player_Start_Location { loc={731,0,225}; };"
        "Player_Start_Location { loc={731,0,225}; };"
        "Player_Start_Location { loc={731,0,225}; };"
        "Player_Start_Location { loc={731,0,225}; };"
        "Start_Point { loc={731,0,230}; }; Finish_Point { loc={731,0,250}; };";
    const Installation game(directory, {overlay.root});
    const auto character = "data/characters/akiko/plrcnf.txt";
    auto race = arcade_race(game, "data/levels/village/tracks/easy/resource_config.txt",
                            character, "data/boards/board_1/boardcnf.txt", 17);
    race.opponents.resize(2);
    LiveRide human(game, race.course, character, career_board(race.human), "night");
    RaceField field(game, race, human);

    const auto start = human.frame().position;
    std::array<glm::vec3, 3> before{};
    for (int tick = 0; tick < 500 && !human.frame().released; ++tick) {
        for (std::size_t lane = 0; lane < before.size(); ++lane) {
            const auto& ride = field.rider(lane);
            require(!ride.frame().released && ride.frame().position == start,
                    "Coincident Arcade riders left the grid before release");
            before[lane] = ride.frame().velocity;
        }
        field.step({}, false);
    }
    // Pair order is (human, 2), (human, 1), (2, 1). Coincident centers
    // choose +X; each pair sees zero published velocity even after earlier hits.
    constexpr std::array<float, 3> sideways{1.5f, -1.5f, 0.f};
    for (std::size_t lane = 0; lane < before.size(); ++lane) {
        const auto& ride = field.rider(lane);
        require(ride.frame().released && ride.frame().position == start &&
                ride.published_velocity() == glm::vec3(0), "Arcade grid did not release before movement");
        require(ride.report().at("rider_contacts") == 2, "Each rider must hit both other riders on release");
        const auto change = ride.frame().velocity - before[lane];
        require(glm::length(change - glm::vec3(sideways[lane], 0, 0)) < .0001f,
                "The three contacts did not use grid order and the unchanged velocity snapshot");
    }
}

void rival_visibility(const char* directory) {
    Workspace overlay(std::filesystem::temp_directory_path() / "rival-visibility");
    const auto folder = overlay.root / "data/levels/village/tracks/easy";
    std::filesystem::create_directories(folder);
    // The grid advances past the first marker before assigning lane zero.
    // The far lane starts along the run but beyond the AI visibility cutoff.
    std::ofstream(folder / "object_data.txt") <<
        "Player_Start_Location { loc={731,0,600}; };"
        "Player_Start_Location { loc={731,0,225}; };"
        "Player_Start_Location { loc={731,0,225.5}; };"
        "Start_Point { loc={731,0,230}; }; Finish_Point { loc={731,0,630}; };";
    const Installation game(directory, {overlay.root});
    auto race = arcade_race(game, "data/levels/village/tracks/easy/resource_config.txt",
                            "data/characters/akiko/plrcnf.txt", "data/boards/board_1/boardcnf.txt", 17);
    race.opponents.resize(2);
    LiveRide human(game, race.course, career_character(race.human), career_board(race.human), "night");
    RaceField field(game, race, human);
    // The actor pass precedes publication of the countdown camera.
    field.step({}, false, [](std::size_t, const LiveRide&, bool visible) {
        require(!visible, "Grid rider visible to the initial observer at the origin");
    });
    for (std::size_t lane = 0; lane < field.size(); ++lane) field.rider(lane).enable_review();
    std::array<bool, 3> seen{};
    field.step({}, false, [&](std::size_t lane, const LiveRide& rival, bool visible) {
        require(lane != field.human_lane() && !rival.frame().blink_hidden,
                "Rival visibility was confused with the player or a recovery blink");
        require(visible == (lane == 1), "Gameplay visibility did not distinguish the near and far rivals");
        const auto position = rival.frame().display_position();
        const auto& path = rival.review().path;
        require(!path.points.empty() && path.points.front().x == position.x && path.points.front().y == position.y &&
                path.points.front().z == position.z, "Review omitted a stationary rival, including the hidden lane");
        seen.at(lane) = true;
    });
    require(seen[1] && seen[2], "No visibility decision reached the effects for a rival");
}

void finish_lines(const char* directory) {
    Workspace overlay(std::filesystem::temp_directory_path() / "finish-lines");
    const auto folder = overlay.root / "data/levels/village/tracks/easy";
    std::filesystem::create_directories(folder);
    constexpr auto markers =
        "Player_Start_Location { loc={741,0,224}; };"
        "Player_Start_Location { loc={731,0,225}; };"
        "Start_Point { loc={731,0,225.1}; }; Finish_Point { loc={731,0,226.3}; };";
    std::ofstream(folder / "object_data.txt") << markers;
    const Installation game(directory, {overlay.root});
    const auto character = "data/characters/akiko/plrcnf.txt";
    auto race = arcade_race(game, "data/levels/village/tracks/easy/resource_config.txt",
                            character, "data/boards/board_1/boardcnf.txt", 17);
    race.opponents.resize(1);
    RouteRecorder route;
    LiveRide human(game, race.course, character, career_board(race.human), "night");
    human.enable_rider_voice(game, character);
    const auto trial = [&](float target) {
        human.restart();
        human.set_time_attack_target(target);
        for (int tick = 0; tick < 500 && !human.frame().terminal(); ++tick) human.step({});
        require(human.frame().phase == RacePhase::finished, "Short trial did not finish");
        return !human.rider_voice().file.empty();
    };
    require(!trial(0), "Solo ride used field victory");
    const auto finish_tick = human.frame().tick;
    const float time = human.frame().elapsed;

    // Arm so the next ordinary point would land on the finish tick.
    human.restart();
    for (unsigned tick = 50; tick < finish_tick; ++tick) human.step({});
    human.record_route(route);
    for (int tick = 1; tick < 50; ++tick) human.step({});
    require(!human.frame().terminal() && route.points().empty(), "Route fixture missed the finish boundary");
    human.step({});
    human.ride_out({});
    require(human.frame().phase == RacePhase::finished && route.points().empty(),
            "Route included the finish tick or runout");

    route = RouteRecorder{};
    human.restart();
    const auto spawn = human.frame().display_position();
    for (int tick = 0; tick < 50; ++tick) human.step({.jump = true});
    const auto points = route.points();
    require(!human.frame().released && points.size() == 1 && points.front().tag == 1 &&
            points.front().x == spawn.x && points.front().z == spawn.z && points.front().parameter == 0,
            "Restart lost the route sink or countdown did not record the stationary pose");
    (void)route.finish();

    require(!trial(time) && trial(time + .001f), "Time trial used rounded time or included a tied record");
    human.set_time_attack_target(0);
    RaceField field(game, race, human);
    for (int tick = 0; tick < 500 && !human.frame().terminal(); ++tick) field.step({}, false);
    require(human.frame().phase == RacePhase::finished && !human.rider_voice().file.empty() &&
            field.rank() == 0 && human.frame().position.z < 226.5f,
            "Victory used final classification or a grace-period pose instead of the leading finish");
    human.ride_out({});
    require(human.rider_voice().file.empty(), "Victory repeated during runout");

    field.restart();
    unsigned rival_updates = 0;
    const auto observe = [&](std::size_t, const LiveRide&, bool) { ++rival_updates; };
    for (int tick = 0; tick < 500 && !human.frame().terminal(); ++tick) field.step_live({}, false, observe);
    const auto live_crossing = human.frame();
    require(live_crossing.phase == RacePhase::finished && field.finish_pending() &&
            field.results().empty() && rival_updates == live_crossing.tick,
            "Live crossing classified early or pre-advanced the rival");
    field.step_live({}, false, observe);
    require(field.finish_pending() && field.results().empty() && rival_updates == live_crossing.tick + 1 &&
            human.frame().position != live_crossing.position && human.frame().tick == live_crossing.tick &&
            human.frame().elapsed == live_crossing.elapsed,
            "Live runout stopped an actor or changed the recorded finish");

    std::ofstream(folder / "object_data.txt") << markers << "Check_Point_1 { loc={731,0,226.65}; };";
    LiveRide missed(game, race.course, character, career_board(race.human), "night", true);
    missed.enable_review();
    missed.enable_rider_voice(game, character);
    missed.set_time_attack_target(.01f);
    for (int tick = 0; tick < 500 && !missed.frame().terminal(); ++tick) missed.step({});
    const auto crossing = missed.frame();
    // The gate post keeps its centiseconds even when the timer rejects
    // the run. A late split must not fill that gap or change the post.
    const auto posted = missed.scored_times();
    require(posted[0] == 0 && posted[2] > 0 && !eligible_race_time(posted),
            "A missed checkpoint erased the finish post or qualified the run");
    require(crossing.phase == RacePhase::missed_checkpoint && crossing.elapsed > .01f &&
            !missed.rider_voice().file.empty(), "Missed split did not pass zero to the victory check");
    require(crossing.crossed_finish(), "A missed checkpoint suppressed the completed rider's runout");
    const auto& review = missed.review();
    require(review.path.points.size() == crossing.tick && review.path.markers.back() == crossing.tick - 1,
            "A failed finish did not mark its actual zero-based sample");

    using namespace std::chrono_literals;
    SimulationClock clock;
    FinishRunout runout;
    // The finish fell inside a two-tick paint batch. Both ticks count;
    // the strict boundary is seen only by the cycle after the last paint.
    runout.painted(clock.advance(20ms));
    for (int painted_ticks = 2; painted_ticks <= 300; ++painted_ticks) {
        require(!runout.replay_due(), "Missed-gate replay started before the runout boundary");
        missed.ride_out({});
        runout.painted(clock.advance(10ms));
    }
    require(runout.replay_due() && missed.frame().position != crossing.position &&
            missed.frame().tick == crossing.tick && missed.frame().elapsed == crossing.elapsed &&
            missed.frame().phase == RacePhase::missed_checkpoint && missed.frame().results == std::array<float, 3>{},
            "Visual runout stopped moving or changed a failed attempt's recorded outcome");
    const auto failed = missed.report();
    require(failed.at("timer_results").at(0) == crossing.elapsed && failed.at("results").at(0) == 0 &&
            failed.at("after_finish_seconds").get<float>() > 2.99f,
            "After a missed finish the raw timer lost a late split or changed the adjudicated result");
    const auto late = review.path.markers.back();
    require(late >= crossing.tick && late < review.path.points.size() &&
            review.path.points.size() == missed.scene_tick() &&
            review.path.points.back().z == missed.frame().display_position().z &&
            missed.gate_ticks()[2] == -1 && missed.scored_times() == posted &&
            missed.posted_times() == std::array{posted[2], 0.f, posted[2]},
            "The late checkpoint must refresh the review and host row, not the crossing");

    const auto replay = overlay.root / "missed.dat";
    bool refused = false;
    try { missed.save_replay(replay, "Akiko"); }
    catch (const std::runtime_error&) { refused = true; }
    require(refused && !std::filesystem::exists(replay), "A missed-gate attempt produced an exported replay");

    missed.restart();
    const auto restart_position = missed.frame().position;
    require(missed.posted_times() == std::array<float, 3>{}, "Late checkpoint posts survived restart");
    missed.ride_out({});
    require(!missed.frame().crossed_finish() && missed.frame().position == restart_position,
            "Restart carried the previous attempt's finish into the new ride");

    // Real field runout keeps posting to the open standings table, without
    // rewriting the actor's crossing snapshot or its v5 gate ticks.
    RaceField late_field(game, race, missed);
    for (int tick = 0; tick < 500 && !late_field.finish_pending(); ++tick) late_field.step_live({}, false);
    const auto field_crossing = missed.frame();
    const auto frozen_times = missed.scored_times();
    const auto ticks = missed.gate_ticks();
    const std::array frozen_ticks{ticks[0], ticks[1], ticks[2]};
    const auto& field_path = missed.review().path;
    require(late_field.finish_pending() && field_crossing.phase == RacePhase::missed_checkpoint &&
            frozen_times[0] == 0 && frozen_times[2] > 0 &&
            field_path.markers.back() == field_crossing.tick - 1,
            "The live field did not open a runout after the missed split");
    for (int tick = 0; tick < 300 && field_path.markers.back() < field_crossing.tick; ++tick)
        late_field.step_live({}, false);
    require(late_field.finish_pending() && late_field.results().empty() &&
            field_path.markers.back() >= field_crossing.tick &&
            missed.frame().phase == RacePhase::missed_checkpoint && missed.frame().tick == field_crossing.tick &&
            missed.frame().elapsed == field_crossing.elapsed && missed.scored_times() == frozen_times &&
            std::ranges::equal(missed.gate_ticks(), frozen_ticks),
            "A real runout split closed the results early or rewrote the crossing snapshot");
    late_field.resolve_live();
    const auto results = late_field.results();
    const auto row = std::ranges::find(results, late_field.human_lane(), &RaceResult::lane);
    require(row != results.end() && row->crossed && !row->eligible && !row->synthesized[0] &&
            row->times[0] == frozen_times[2] && row->times[2] == frozen_times[2],
            "The missed finisher's real runout split was dropped or synthesized");

    const auto check_timed_runout = [&](RacePhase expected) {
        const auto board = career_board(race.human);
        LiveRide projected_ride(game, race.course, character, board, "night", false, RaceDistance::FirstCheckpoint);
        LiveRide live_ride(game, race.course, character, board, "night", false, RaceDistance::FirstCheckpoint);
        JudgedRide projected(game, projected_ride, race.course, character, {}, 0);
        JudgedRide live(game, live_ride, race.course, character, {}, 0);
        for (int tick = 0; tick < 500 && !projected_ride.frame().terminal(); ++tick) {
            projected.step({});
            live.step({});
        }
        const auto crossing_report = projected_ride.report();
        const auto split_at_crossing = projected.posted_split();
        require(projected_ride.frame().phase == expected && live_ride.frame().phase == expected &&
                (expected == RacePhase::missed_checkpoint ? split_at_crossing == 0 : split_at_crossing > 0),
                "Timed runout fixture did not hit the expected crossing");

        projected.project_runout();
        while (!live.replay_due()) live.step({});
        require(projected.posted_split() == live.posted_split() && projected.posted_split() > 0 &&
                (split_at_crossing == 0 || projected.posted_split() == split_at_crossing),
                "Timed projection dropped a late checkpoint or changed a valid split");
        require(projected_ride.report() == crossing_report &&
                projected_ride.posted_times().front() == split_at_crossing &&
                projected.runout_ticks() == live.runout_ticks(),
                "Timed projection changed the crossing snapshot or dispatched a different runout");
    };
    check_timed_runout(RacePhase::missed_checkpoint);
    std::ofstream(folder / "object_data.txt") << markers << "Check_Point_1 { loc={731,0,225.8}; };";
    check_timed_runout(RacePhase::finished);
}

void runout_return(const char* directory) {
    Workspace overlay(fs::temp_directory_path() / "runout-return");
    const auto folder = overlay.root / "data/levels/village/tracks/easy";
    fs::create_directories(folder);
    std::ofstream(overlay.root / "data/detail_config.txt")
        << "object_location_offset_x=0; object_location_offset_z=0;";
    // The marker is behind the split, so sweeping the teleport would
    // replace the review's finish mark with a checkpoint on the return tick.
    std::ofstream(folder / "object_data.txt") << R"(
        Player_Start_Location { loc={741,0,224}; };
        Player_Start_Location { loc={731,0,225}; };
        Start_Point { loc={731,0,225.1}; };
        Check_Point_1 { loc={731,0,225.8}; };
        Finish_Point { loc={731,0,226.3}; };
        Fence { safety_spline=1; control_points={{732,0,221},{732,0,222},{732,0,223},{732,0,224}}; };
    )";
    const Installation game(directory, {overlay.root});
    const auto character = "data/characters/akiko/plrcnf.txt";
    auto race = arcade_race(game, "data/levels/village/tracks/easy/resource_config.txt",
                            character, "data/boards/board_1/boardcnf.txt", 17);
    race.opponents.resize(1);
    LiveRide human(game, race.course, character, career_board(race.human), "night");
    RaceField field(game, race, human);
    human.enable_review();
    for (int tick = 0; tick < 500 && !human.frame().terminal(); ++tick) field.step_live({}, false);
    const auto crossing = human.frame();
    const auto rank = field.rank();
    const auto& review = human.review().path;
    const auto finish_mark = review.markers.back();
    require(crossing.phase == RacePhase::finished && field.finish_pending() && rank > 0 &&
            crossing.position.z > 225.8f && finish_mark == crossing.tick - 1,
            "Runout return fixture did not reach a live, valid finish");

    field.step_live({}, true);
    const auto returned = human.frame();
    require(std::abs(returned.position.x - 732.f) < .2f && returned.position.z < 225.f &&
            human.report().at("manual_recoveries") == 1,
            "Return during runout did not relaunch at the stored safety marker");
    require(review.points.size() == crossing.tick + 1 && review.points.back().x == returned.position.x &&
            review.points.back().z == returned.position.z,
            "Runout return was not captured as a live review sample");

    field.step_live({}, false);
    const auto& after = human.frame();
    require(human.report().at("manual_recoveries") == 1 && after.position != returned.position &&
            human.scene_tick() == crossing.tick + 2,
            "Runout return repeated or stopped the next live dispatch");
    require(field.finish_pending() && field.results().empty() && field.rank() == rank &&
            after.phase == crossing.phase && after.tick == crossing.tick && after.elapsed == crossing.elapsed &&
            after.results == crossing.results && review.markers.back() == finish_mark,
            "Runout return advanced to replay or changed the crossing snapshot or gate marks");
}

void namesake_checkpoint_posts(const char* directory) {
    Workspace overlay(fs::temp_directory_path() / "namesake-checkpoints");
    const auto folder = overlay.root / "data/levels/village/tracks/easy";
    fs::create_directories(folder);
    // The human starts and misses the finish on the same sweep. The CPU
    // starts ahead of those planes, crosses the split first, and shares the
    // name with the human, whose frozen zero reaches that split in runout.
    std::ofstream(folder / "object_data.txt") <<
        "Player_Start_Location { loc={735,0,226}; };"
        "Player_Start_Location { loc={731,0,225}; };"
        "Start_Point { loc={731,0,225.1}; }; Finish_Point { loc={731,0,225.1}; };"
        "Check_Point_1 { loc={731,0,227}; };";
    const Installation game(directory, {overlay.root});
    constexpr auto character = "data/characters/akiko/plrcnf.txt";
    auto selection = arcade_race(game, "data/levels/village/tracks/easy/resource_config.txt",
                                 character, "data/boards/board_1/boardcnf.txt", 17);
    selection.opponents.resize(1);
    selection.human.name = selection.opponents.front().name;
    LiveRide human(game, selection.course, character, career_board(selection.human), "night");
    RaceField field(game, selection, human);
    human.enable_review();

    for (const bool include_late_split : {false, true}) {
        if (include_late_split) field.restart(field.draw());
        const auto& rival = field.rider(1);
        for (int tick = 0; tick < 500 && !field.finish_pending(); ++tick) field.step_live({}, false);
        const auto crossing = human.frame();
        const auto frozen_times = human.scored_times();
        const auto ticks = human.gate_ticks();
        const std::array frozen_ticks{ticks[0], ticks[1], ticks[2]};
        require(field.finish_pending() && crossing.phase == RacePhase::missed_checkpoint &&
                crossing.elapsed == 0 && frozen_ticks[2] < 0 && rival.gate_ticks()[2] < 0,
                "The same-sweep finish must leave the human at zero before either split");

        for (int tick = 0; tick < 300 && rival.gate_ticks()[2] < 0; ++tick) field.step_live({}, false);
        const int first_tick = rival.gate_ticks()[2];
        const float first_split = rival.frame().results[0], first_post = rival.scored_times()[0];
        require(first_tick >= 0 && first_split > 0 && first_post > 0,
                "The running namesake did not cross the split with nonzero elapsed time");
        field.step_live({}, false);
        const float repeated_post = rival.scored_times()[0];
        const auto& review = human.review();
        require(rival.gate_ticks()[2] > first_tick && repeated_post > first_post &&
                rival.frame().results[0] == first_split && review.path.markers.back() < crossing.tick,
                "A repeated crossing must refresh the standing without relatching the split");

        if (include_late_split) {
            for (int tick = 0; tick < 300 && review.path.markers.back() < crossing.tick; ++tick)
                field.step_live({}, false);
            require(review.path.markers.back() >= crossing.tick && human.frame().elapsed == 0 &&
                    human.scored_times() == frozen_times && std::ranges::equal(human.gate_ticks(), frozen_ticks),
                    "The late zero split did not cross the plane with the crossing snapshot still frozen");
        }
        require(field.finish_pending() && field.results().empty(), "Live split posting closed the field early");
        field.end_round(RaceField::End::quit);
        const auto rows = field.results();
        require(rows.size() == 2 && rows[0].lane == 0 && rows[0].crossed &&
                rows[0].times[0] == (include_late_split ? 0.f : repeated_post) &&
                rows[1].lane == 1 && !rows[1].crossed && rows[1].times == std::array<float, 3>{},
                "The latest namesake callback, including zero, must write the first matching row");
    }
}

void namesake_finish(const char* directory) {
    // Keep the Village terrain and paths. The human starts past both
    // planes, while the second lane crosses them in a little over a metre.
    Workspace overlay(std::filesystem::temp_directory_path() / "short-field");
    const auto folder = overlay.root / "data/levels/village/tracks/easy";
    std::filesystem::create_directories(folder);
    std::ofstream(folder / "object_data.txt") <<
        "Player_Start_Location { loc={731,0,225}; };"
        "Player_Start_Location { loc={733,0,230}; };"
        "Start_Point { loc={731,0,225.1}; };"
        "Finish_Point { loc={731,0,226.3}; };";
    const Installation game(directory, {overlay.root});
    auto selection = arcade_race(game, "data/levels/village/tracks/easy/resource_config.txt",
                                 "data/characters/akiko/plrcnf.txt", "data/boards/board_1/boardcnf.txt", 17);
    selection.opponents.resize(1);
    selection.human.name = selection.opponents.front().name;
    LiveRide human(game, selection.course, career_character(selection.human), career_board(selection.human), "night");
    RaceField field(game, selection, human);
    for (int repeat = 0; repeat < 2; ++repeat) {
        if (repeat) field.restart();
        for (int tick = 0; tick < 500 && !field.rider(1).frame().terminal(); ++tick) field.step({}, false);
        require(field.rider(1).frame().phase == RacePhase::finished && !human.frame().terminal() &&
                field.results().empty(), "Namesake crossing should start the wait, not finish the human");
        const auto crossing = human.frame().tick;
        const auto seconds = field.rider(1).frame().elapsed;
        require(field.report().at("finished_routes").empty(),
                "Route result survived restart or was published on the crossing tick");
        field.step({}, false);
        const auto report = field.report();
        const auto& routes = report.at("finished_routes");
        require(routes.size() == 1 && routes.front().at("route") == report.at("riders").at(1).at("route") &&
                routes.front().at("seconds") == seconds && seconds > 0,
                "Pilot failed to publish the route ordinal and raw clock on the first runout update");
        for (int tick = 1; tick < 300; ++tick) field.step({}, false);
        require(field.results().empty() && human.frame().tick == crossing + 300,
                "Namesake grace period ended early or stopped local input");
        field.step({}, false);
        require(human.frame().phase == RacePhase::timed_out && human.frame().terminal() &&
                human.scored_times()[2] == 0 && field.results().size() == 2,
                "Namesake timeout posted a false local finish or stranded the race");
        require(!human.frame().crossed_finish(), "A rival-triggered timeout armed the local rider's replay");
    }

    field.restart();
    human.enable_review();
    auto& cpu = field.rider(1);
    cpu.enable_review();
    for (int tick = 0; tick < 500 && !field.finish_pending(); ++tick) field.step_live({}, false);
    const auto crossing = human.frame().tick;
    const auto cpu_finish = cpu.frame().tick;
    const auto finish_pose = cpu.review().path.points.back();
    require(field.finish_pending() && field.results().empty() && !human.frame().terminal(),
            "The namesake's crossing did not start the live wait independently of the human");

    using namespace std::chrono_literals;
    SimulationClock clock;
    FinishRunout runout;
    const auto stalled = clock.advance(3s);
    for (int tick = 0; tick < stalled.dispatches; ++tick) field.step_live({}, false);
    runout.painted(stalled);
    require(!runout.replay_due() && field.results().empty() &&
            human.frame().tick == crossing + unsigned(stalled.dispatches) && !human.frame().terminal(),
            "Three seconds of host time ended the running rider or simulated dropped cycles");

    field.step_live({}, false);
    runout.painted(clock.advance(10ms));
    require(runout.replay_due() && field.results().empty() && !human.frame().terminal(),
            "A paint published results before the next race cycle");
    field.step_live({}, false);
    field.resolve_live();
    require(!field.finish_pending() && field.results().size() == 2 &&
            human.frame().phase == RacePhase::timed_out && !human.frame().crossed_finish() &&
            human.frame().tick == crossing + unsigned(stalled.dispatches) + 2 && human.scored_times()[2] == 0,
            "The host timeout did not classify the field without inventing a local finish");
    const auto& local_path = human.review().path;
    const auto& rival_path = cpu.review().path;
    require(local_path.points.size() == human.scene_tick() && local_path.points.size() == rival_path.points.size() &&
            cpu.frame().tick == cpu_finish && rival_path.points.back().z != finish_pose.z,
            "Review dropped or projected dispatches after the CPU's score clock stopped");
    require(local_path.markers.front() > 0 && local_path.markers.front() < cpu_finish - 1 &&
            rival_path.markers.front() == cpu_finish - 1,
            "The namesake's finish replaced the unfinished local rider's start marker");
}

void village_launch(const Installation& game) {
    // The timed DATs store a name, not a character. The 60 kg tuning
    // reproduces their launch; Akiko's lighter body has different drag.
    LiveRide ride(game, "data/levels/village/tracks/easy/resource_config.txt", "data/characters/vincent/plrcnf.txt",
                  "data/boards/board_1/boardcnf.txt", "night");
    const auto reference = read_replay_motion(game.require("data/levels/village/tracks/easy/replays/replay_0.dat"));
    bool first_ground_feedback = false;
    for (unsigned tick = 0; tick < 405; ++tick) {
        const auto previous = ride.frame().display_position();
        const bool was_grounded = ride.frame().released && !ride.frame().airborne;
        const float old_speed = ride.frame().speed;
        ride.step({});
        if (tick < 325) {
            const auto& recorded = reference.points.at(tick);
            require(ride.frame().display_position() == glm::vec3(recorded.x, recorded.y, recorded.z) &&
                    ride.frame().previous_display_position == previous &&
                    ride.frame().airborne == bool(reference.no_contact.at(tick)),
                    "Village countdown or release pose differs from the original timed replay");
        }
        const auto vibration = ride.vibration();
        if (!was_grounded) {
            require(vibration.amplitude == 0 && vibration.frequency == 0,
                    "Countdown or previous airborne tick produced feedback");
        } else if (!first_ground_feedback) {
            const auto expected = ground_ride_vibration(old_speed, 0, 41);
            require(expected.amplitude > 0 && vibration.amplitude == expected.amplitude &&
                    vibration.frequency == expected.frequency,
                    "First grounded update did not use the first draw and previous speed");
            first_ground_feedback = true;
        }
    }
    require(first_ground_feedback, "Village start never exercised the grounded feedback update");
    ride.restart();
    require(ride.vibration().amplitude == 0 && ride.vibration().frequency == 0,
            "Restart retained the old feedback sample");
}

void ordered_rider_settings(const char* directory) {
    Workspace overlay(fs::temp_directory_path() / "rider-settings");
    const auto folder = overlay.root / "data/characters";
    fs::create_directories(folder / "akiko");
    std::ofstream(folder / "akiko/plrcnf.txt") << "mass=40; mass=60; Mass=70;";
    std::ofstream(folder / "plrgencnf.txt") << "reference_speed=21; reference_speed=19; REFERENCE_SPEED=22;";
    std::ofstream(folder / "morph_cnf.txt") << "down_morphing_speed=.125; down_morphing_speed=.25; Down_morphing_speed=.5;";
    const Installation game(directory, {overlay.root});
    const RiderConfig config(game, "data/characters/akiko/plrcnf.txt");
    require(config.mass == 60 && rider_reference_speed(config.general) == 19,
            "Rider assignment lost order or allowed a case variant to replace a registered field");
    const RideAnimator pose(config);
    require(pose.current().pose.first.second_weight == .25f, "Initial squat ignored the final authored morph rate");
    std::ofstream(folder / "morph_cnf.txt") << "down_morphing_speed=invalid; down_morphing_speed=.25;";
    try { RideAnimator invalid(config); }
    catch (const std::runtime_error&) { return; }
    throw std::logic_error("A later assignment hid an invalid morph rate");
}

void village_transitions(const Installation& game) {
    const auto guide = read_replay_animations(game.require("data/levels/village/tracks/easy/replays/guide.dat"));
    RideAnimator animator(RiderConfig{game, "data/characters/akiko/plrcnf.txt"});
    DownhillState rider{};
    rider.motion.no_contact = true;
    RidePoseInput input{};
    const auto enter = [&](int label) {
        animator.reset();
        input.state = label;
        for (int i = 0; animator.state() != label && i < 20; ++i) animator.step(input, rider, {});
        require(animator.state() == label, "Guide animation did not enter the requested state");
    };
    const auto match = [](const auto& a, const auto& b) {
        return a.first.index == b.first.index && a.second.index == b.second.index &&
               a.first.phase == b.first.phase && a.second.phase == b.second.phase &&
               a.second_weight == b.second_weight;
    };
    // Requests reconstructed from the guide's clip changes, not recorded
    // keys. Landing freezes a partially completed change from 32 to 30.
    enter(6);
    for (unsigned sample = 8386; sample <= 8520; ++sample) {
        input.trick = sample < 8461 ? 5 : 3;
        if (sample >= 8501) input.state = 8;
        const auto& pose = animator.step(input, rider, {}).pose;
        const auto& expected = guide.at(sample).pose;
        require(match(pose.first, expected.first) && pose.second_weight == expected.second_weight &&
                (sample < 8502 || match(pose.second, expected.second)),
                "Grab change or landing handoff differs from the Village guide");
    }

    // Clip 27 here runs at the tumble rate from .25, not the grab rate.
    input = {};
    input.tumble = 4;
    enter(2);
    for (unsigned sample = 11770; sample <= 11827; ++sample)
        require(match(animator.step(input, rider, {}).pose.first, guide.at(sample).pose.first),
                "Cleared tumble direction lost the guide's clip or phase");
}

void countdown_return(const char* directory) {
    Workspace overlay(fs::temp_directory_path() / "countdown-return");
    const auto folder = overlay.root / "data/levels/village/tracks/easy";
    fs::create_directories(folder);
    std::ofstream(overlay.root / "data/detail_config.txt")
        << "object_location_offset_x=0; object_location_offset_z=0;";
    std::ofstream(folder / "object_data.txt") << R"(
        Player_Start_Location { loc={731,0,225}; };
        Start_Point { loc={731,0,230}; }; Finish_Point { loc={731,0,250}; };
        Fence { safety_spline=1; control_points={
            {730.8125,0,223.25},{730.875,0,223.5},{730.9375,0,223.75},{731,0,224},
            {731.0625,0,224.25},{731.125,0,224.5},{731.1875,0,224.75},{731.25,0,225},
            {731.3125,0,225.25},{731.375,0,225.5},{731.4375,0,225.75},{731.5,0,226}
        }; };
    )";
    const Installation game(directory, {overlay.root});
    LiveRide ride(game, "data/levels/village/tracks/easy/resource_config.txt", "data/characters/akiko/plrcnf.txt",
                  "data/boards/board_1/boardcnf.txt", "night");
    ride.step({});
    const auto before = ride.frame();
    ride.step({}, true);
    const auto returned = ride.frame();
    // The stationary spawn projects onto x = 731 + (z - 224) / 4.
    require(std::abs(returned.position.x - 731.2353f) < .005f &&
            std::abs(returned.position.z - 224.9412f) < .009f &&
            returned.previous_display_position == before.display_position() &&
            ride.published_velocity() == glm::vec3(0),
            "Countdown Return did not place the stationary rider at the safety marker");
    require(!returned.released && returned.phase == before.phase && returned.elapsed == before.elapsed &&
            returned.tick == before.tick + 1 && returned.seconds_to_release < before.seconds_to_release,
            "Countdown Return restarted the countdown or released the rider");
    ride.step({});
    require(ride.frame().position == returned.position, "Countdown Return did not hold the new position");

    ride.restart();
    const auto neutral = ride.foot_animation().pose.first.first.phase;
    ride.step({.left = true});
    const auto left = ride.foot_animation().pose.first.first.phase;
    ride.step({.right = true});
    require(left > neutral && ride.foot_animation().pose.first.first.phase == left,
            "The first poll did not prime and hold the countdown board");
    ride.step({.right = true}, true);
    require(ride.foot_animation().pose.first.first.phase < neutral && !ride.frame().released,
            "Return did not prime the board from the new held input during countdown");

    const auto release = [&] {
        ride.restart();
        for (int tick = 0; tick < 301; ++tick) ride.step({});
        require(ride.frame().released && ride.frame().position == before.position,
                "Countdown fixture moved without a Return");
    };
    release();
    ride.step({}, true); // Return on the first movement update (302).
    const auto early = ride.frame();
    release();
    ride.step({});
    require(ride.frame().position.z > before.position.z + .02f, "Fixture did not move far enough to advance the marker");
    ride.step({}, true); // Return on update 303, before the next refresh at 311.
    const auto& late = ride.frame();
    require(std::abs(late.position.x - early.position.x) < .001f &&
            std::abs(late.position.z - early.position.z) < .001f &&
            late.tick == early.tick + 1 && late.phase == early.phase && late.elapsed == early.elapsed,
            "Release restarted the marker cadence or Return changed the unarmed race clock");
}

void installed(const char* directory) {
    rider_contacts(directory);
    overlapping_arcade_grid(directory);
    rival_visibility(directory);
    finish_lines(directory);
    runout_return(directory);
    namesake_checkpoint_posts(directory);
    namesake_finish(directory);
    ordered_rider_settings(directory);
    countdown_return(directory);
    const Installation game(directory);
    measured_day_jump(game);
    air_runout(directory, game, village_air(game));
    air_missed_checkpoint(directory, game);
    village_launch(game);
    village_transitions(game);
    // Same Practice course, two weather files. The third authored camera
    // has a 5-unit setback for halfpipe movement, 4 for downhill.
    for (const auto weather : {std::string_view("day"), std::string_view("sunset")}) {
        LiveRide practice(game, "data/levels/practice/tracks/easy/resource_config.txt",
                          "data/characters/akiko/plrcnf.txt", "data/boards/board_1/boardcnf.txt", weather);
        LiveCamera camera(game, practice, "data/levels/practice/tracks/easy/", 3, 1, false, true);
        for (int tick = 0; tick < 320; ++tick) {
            practice.step({});
            camera.follow(practice);
        }
        const float radius = glm::length(camera.pose.eye - practice.frame().display_position());
        const float expected = std::sqrt(weather == "day" ? 26.f : 17.f);
        require(!camera.shot && std::abs(radius - expected) < .002f, "Practice used the wrong weather camera");
    }
    RouteRecorder jumping_route;
    LiveRide ride(game, "data/levels/village/tracks/easy/resource_config.txt", "data/characters/akiko/plrcnf.txt",
                  "data/boards/board_1/boardcnf.txt", "night");
    const auto start = ride.frame().position;
    require(ride.audio_input().position == start, "Sound used a display sample before the first capture");
    for (unsigned tick = 0; tick < 325; ++tick) {
        const auto previous = ride.frame().display_position();
        ride.step({});
        if (tick == 0)
            require(ride.audio_input().position == ride.frame().display_position(),
                    "Sound ignored the first countdown pose");
        const float lift = tick < 302 ? .035f : .05f;
        require(ride.frame().display_y == ride.frame().position.y - lift &&
                ride.frame().previous_display_position == previous, "Akiko's launch lost the initial filter step");
    }
    ride.restart();
    require(ride.audio_input().position == start, "Sound retained the previous race's captured pose");
    LiveRide goofy(game, "data/levels/village/tracks/easy/resource_config.txt", "data/characters/akiko/plrcnf.txt",
                   "data/boards/board_1/boardcnf.txt", "night", false, RaceDistance::Full, true);
    const auto& reversed = goofy.frame();
    require(reversed.reversed && reversed.position == start && reversed.velocity == ride.frame().velocity &&
            reversed.rotation[2] == -ride.frame().rotation[2] && reversed.rotation[1] == ride.frame().rotation[1],
            "Goofy should reverse the board without reversing downhill momentum");
    for (int i = 0; i < 380; ++i) goofy.step({});
    goofy.step({}, true);
    require(reversed.reversed && reversed.position.z > start.z, "Return to track lost the starting stance");
    goofy.restart();
    require(reversed.reversed && reversed.rotation[2] == -ride.frame().rotation[2], "Restart lost the selected stance");
    for (int i = 0; i < 301 + 420; ++i) goofy.step({});
    require(reversed.reversed && reversed.falling &&
            reversed.position == glm::vec3(734.432312f, -450.776367f, 254.295837f) &&
            reversed.velocity == glm::vec3(-.531005859f, .106811523f, .315856934f),
            "Goofy truck collision drifted from the observed Village Easy coast");
    const auto run = [&] {
        for (int i = 0; i < 301; ++i) ride.step({});
        require(ride.frame().released && ride.frame().position == start, "Moving before the original countdown gate");
        ride.step({});
        require(ride.frame().position.z > start.z, "Motion did not begin at the player release tick");
        RideActions keys{};
        bool shifted = false;
        for (int i = 1; i < 140; ++i) {
            keys.forward = i >= 40;
            ride.step(keys);
            const auto& frame = ride.frame();
            if (!shifted && frame.position.y != frame.display_y) {
                shifted = true;
                require(ride.audio_input().position.y == frame.display_y,
                        "Sound probes used the uncorrected physics origin");
            }
        }
        require(shifted, "No display correction during the push");
        const auto riding = ride.report();
        require(riding.at("pushes") == 1 && riding.at("phase") == "running", "Push did not carry the rider across start");
        return riding;
    };
    const auto first = run();
    ride.record_route(jumping_route);
    RideActions held{};
    held.jump = true;
    for (int i = 0; i < 60; ++i) ride.step(held);
    require(ride.frame().jump_load > 0 && std::ranges::none_of(jumping_route.points(), [](const AiRoutePoint& point) {
        return point.tag == 2;
    }), "A held jump charge was recorded before transfer");
    unsigned recorded_jumps = 0;
    float released_charge = 0;
    for (int i = 0; i < 12; ++i) {
        const auto before = jumping_route.points().size();
        ride.step({});
        if (i == 0) released_charge = ride.frame().jump_load;
        const auto position = ride.frame().display_position();
        for (const auto& point : jumping_route.points().subspan(before)) {
            if (point.tag != 2) continue;
            ++recorded_jumps;
            require(ride.report().at("jumps") == 1 && released_charge > 0 && point.parameter == released_charge &&
                    point.x == position.x && point.z == position.z,
                    "Route jump did not carry the transferred charge and current captured pose");
        }
    }
    require(ride.report().at("jumps") == 1 && recorded_jumps == 1, "Held jump failed to transfer and record once");
    (void)jumping_route.finish();
    const auto before_return = ride.frame().display_position();
    ride.step({}, true);
    require(!ride.frame().falling && ride.report().at("manual_recoveries") == 1, "Manual reset missed or repeated");
    require(ride.frame().display_y == ride.frame().position.y - .035f &&
            ride.frame().previous_display_position == before_return, "Return lost the primed or previous display pose");
    ride.restart();
    require(run() == first, "A jump, marker or input escaped restart");
    schedules(ride);

    // US Village Easy, no keys: the first corner hits the fitted truck
    // at movement step 303. A local-space ray hits the same face but
    // gives a different impulse, which accumulates through separation.
    ride.restart();
    for (int i = 0; i < 301 + 302; ++i) ride.step({});
    require(ride.collision_sound().file.empty(), "Truck sound preceded the sweep");
    ride.step({});
    const auto crash = ride.collision_sound();
    require(crash.file == "data/snd/gen_coll.au" && std::abs(crash.position.x - 741.766f) < .001f &&
                std::abs(crash.position.z - 252.486f) < .001f,
            "Truck impact missed its placement or played a different class's sound");
    require(ride.frame().velocity == glm::vec3(-2.7218244076f, .3697716594f, .4498253465f),
            "Coasting into the truck produced the wrong impact velocity");
    for (int i = 303; i < 420; ++i) ride.step({});
    require(ride.frame().position == glm::vec3(734.6427002f, -450.8931885f, 253.6939850f),
            "Truck separation drifted from the original coast");
    // Original neutral controls through the first automatic recovery.
    for (int i = 420; i < 654; ++i) ride.step({});
    require(ride.frame().falling && ride.frame().position == glm::vec3(734.501892f, -450.772003f, 253.825272f),
            "Truck fall ended before recovery");
    ride.step({});
    require(!ride.frame().falling && ride.frame().position == glm::vec3(731.225830f, -452.004913f, 253.388519f) &&
            ride.frame().velocity == glm::vec3(-.453991681f, .391390473f, 3.47188163f),
            "Automatic recovery missed the safety path or release tick");
    require(ride.frame().display_y == ride.frame().position.y - .035f, "Automatic recovery kept the fall lift");
    std::cout << "Countdown, start, push, jump, return, restart, eight schedules, impact and recovery passed\n";
}
} // namespace

int main(int argc, char** argv) {
    const std::string_view mode = argc > 1 ? argv[1] : "";
    if (argc > 2 && mode == "--runout-return") {
        for (int i = 2; i < argc; ++i) runout_return(argv[i]);
        return 0;
    }
    if ((argc == 4 && (mode == "--finish" || mode == "--practice")) ||
        (argc == 5 && (mode == "--event" || mode == "--race" || mode == "--qualify")) ||
        (argc == 6 && mode == "--network") ||
        ((argc == 5 || argc == 6) && (mode == "--solo" || mode == "--arcade"))) {
        const Installation game(argv[2]);
        const char* config = argc >= 5 ? argv[3] :
                             mode == "--practice" ? "data/levels/practice/tracks/easy/resource_config.txt" :
                                                    "data/levels/village/tracks/easy/resource_config.txt";
        const char* line = argc == 6 ? argv[5] : mode == "--event" || mode == "--practice" ? "guide" : "0";
        finish_course(game, mode, config, argv[argc == 4 ? 3 : 4], line);
        return 0;
    }
    commands();
    sweep();
    vibration_curve();
    braking_measurement_edges();
    measurement_edges();
    for (int i = 1; i < argc; ++i) installed(argv[i]);
}
