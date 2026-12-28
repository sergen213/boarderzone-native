#include "live_ride.hpp"
#include "diagnostic_pilot.hpp"
#include "downhill.hpp"
#include "replay_director.hpp"
#include "ride_animation.hpp"
#include "rider_config.hpp"
#include "race_field.hpp"
#include "network_field.hpp"
#include "arcade.hpp"
#include "ride_objects.hpp"
#include "ride_script.hpp"
#include "ride_metrics.hpp"
#include "trajectory.hpp"
#include "simulation_clock.hpp"
#include "workspace.hpp"
#include <algorithm>
#include <fstream>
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
    require(data.at("first_braking_stop").at("stopped_tick") == 304, "Stop included confirmation window");
    require(data.at("speed_thresholds")[2].at("seconds_from_release").is_null(), "Missing speed reported as zero");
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
    LiveRide ride(game, selection.course, selection.player, selection.board, selection.weather, false,
                  qualify ? RaceDistance::FirstCheckpoint : RaceDistance::Full);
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
        field.emplace(game, *session, ride);
    }
    if (mode == "--arcade") {
        selection.arcade_seed = 1;
        arcade.emplace(arcade_race(game, config, selection.player, selection.board, *selection.arcade_seed));
        field.emplace(game, *arcade, ride);
    }
    std::string reference = "guide";
    if (line != "guide") {
        require(line.size() == 1 && line[0] >= '0' && line[0] <= '4', "Select steering line 0–4 or guide");
        reference = "replay_" + std::string(line);
    }
    const auto path = read_trajectory(game.require(course_content_directory(selection.course) +
                                                   "replays/" + reference + ".dat"));
    DiagnosticPilot pilot(path), peer_pilot(path);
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
        else ride.step(keys, recover);
    }
    recorder.finish();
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

void village_air(const Installation& game) {
    constexpr auto course = "data/levels/village/ramp/resource_config.txt";
    LiveRide ride(game, course, "data/characters/akiko/plrcnf.txt", "data/boards/board_1/boardcnf.txt", "night");
    // US Arcade → Air: 301 countdown polls, then 1,892 movement steps.
    const auto& frame = ride.frame();
    LiveCamera camera(game, ride, course_content_directory(course), 4);
    bool switched_on_fall = false, returned = false;
    for (int tick = 0; tick < 2193; ++tick) {
        ride.step({.jump = tick >= 564 && tick < 639});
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
    const auto& rival = field.rider(1);
    glm::vec3 after{};
    for (int repeat = 0; repeat < 2; ++repeat) {
        if (repeat) field.restart();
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
    const float time = human.frame().elapsed;
    require(!trial(time) && trial(time + .001f), "Time trial used rounded time or included a tied record");
    human.set_time_attack_target(0);
    RaceField field(game, race, human);
    for (int tick = 0; tick < 500 && !human.frame().terminal(); ++tick) field.step({}, false);
    require(human.frame().phase == RacePhase::finished && !human.rider_voice().file.empty() &&
            field.rank() == 0 && human.frame().position.z < 226.5f,
            "Victory used final classification or a grace-period pose instead of the leading finish");
    human.ride_out({});
    require(human.rider_voice().file.empty(), "Victory repeated during runout");

    std::ofstream(folder / "object_data.txt") << markers << "Check_Point_1 { loc={731,0,248}; };";
    LiveRide missed(game, race.course, character, career_board(race.human), "night");
    missed.enable_rider_voice(game, character);
    missed.set_time_attack_target(.01f);
    for (int tick = 0; tick < 500 && !missed.frame().terminal(); ++tick) missed.step({});
    require(missed.frame().phase == RacePhase::missed_checkpoint && missed.frame().elapsed > .01f &&
            !missed.rider_voice().file.empty(), "Missed split did not pass zero to the victory check");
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
    }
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

void installed(const char* directory) {
    rider_contacts(directory);
    finish_lines(directory);
    namesake_finish(directory);
    ordered_rider_settings(directory);
    const Installation game(directory);
    village_air(game);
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
    RideActions held{};
    held.jump = true;
    for (int i = 0; i < 60; ++i) ride.step(held);
    for (int i = 0; i < 12; ++i) ride.step({});
    require(ride.report().at("jumps") == 1, "Held jump failed to transfer to the body");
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
    measurement_edges();
    for (int i = 1; i < argc; ++i) installed(argv[i]);
}
