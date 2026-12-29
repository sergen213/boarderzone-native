#include "network_field.hpp"
#include "race_field.hpp"
#include "rival_pilot.hpp"
#include "installation.hpp"
#include "roster_items.hpp"
#include "workspace.hpp"
#include <array>
#include <fstream>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <vector>

namespace {
using namespace boarder;

void require(bool ok, const char* message) {
    if (!ok) throw std::logic_error(message);
}

void reject(NetworkField& field, const FieldTick& input) {
    const auto before = field.checksum();
    try {
        field.step(input);
    } catch (const std::runtime_error&) {
        require(field.checksum() == before, "Rejected input modified the race");
        return;
    }
    throw std::logic_error("Invalid field tick accepted");
}

LiveRide local_ride(const Installation& game, const LobbyState& lobby) {
    const auto& player = lobby.seats.at(lobby.local_lane).rider;
    return LiveRide(game, lobby.rules.course, player.player, player.board, lobby.rules.weather,
                    false, RaceDistance::Full, player.goofy);
}

RecoveryView presentation_view(const NetworkField& field, unsigned lane, bool visible) {
    return {field.snapshot(lane).body().position + glm::vec3(0, 0, visible ? -10.f : 10.f)};
}

void close_grid(const char* directory, const Catalog& catalog) {
    Workspace overlay(std::filesystem::temp_directory_path() / "network-grid");
    const auto folder = overlay.root / "data/levels/village/tracks/easy";
    std::filesystem::create_directories(folder);
    std::ofstream(folder / "object_data.txt") <<
        "Player_Start_Location { loc={731,0,225}; };"
        "Player_Start_Location { loc={731,0,225.25}; };"
        "Start_Point { loc={731,0,240}; }; Finish_Point { loc={731,0,260}; };";
    const Installation game(directory, {overlay.root});
    LobbyState lobby{{catalog.edition, "data/levels/village/tracks/easy/resource_config.txt", "night", 2, 1, 500}, {}, 0};
    for (const auto* name : {"Trailing", "Leading"})
        lobby.seats.push_back({{name, "data/characters/akiko/plrcnf.txt", "data/boards/board_1/boardcnf.txt"}, true});
    auto trailing = local_ride(game, lobby);
    NetworkField field(game, lobby, trailing);
    const auto& leading = field.rider(1);
    const auto launch = trailing.frame().velocity;
    field.step({field.tick()});
    require(field.rank() == 1, "Undelivered remote start marker affected the live place");
    field.step({field.tick()});
    require(!field.snapshot(1).ready() && field.rank() == 2,
            "First delivered remote position did not affect the live place");
    const auto countdown = [&](bool present) {
        while (!trailing.frame().released && !field.finished()) {
            require(trailing.frame().velocity == launch, "Remote touched a rider held at the start");
            field.step({field.tick()});
            if (present) field.observe_presentation(1, presentation_view(field, 1, false));
        }
        require(trailing.frame().released && leading.frame().released, "Close grid did not release");
    };
    countdown(false);
    require(field.rank() == 2 && trailing.frame().velocity.z < launch.z && leading.frame().velocity.z > launch.z,
            "Both local perspectives should separate on release");
    const auto release = field.tick();
    field.step({release});
    // Both still see a stationary opponent. Only the trailing rider is
    // approaching it: no reciprocal write to the real leading rider.
    require(trailing.report().at("rider_contacts") == 2 && leading.report().at("rider_contacts") == 1,
            "Contact used live peer velocity or applied a return hit");
    const auto checksum = field.checksum();
    field.restart();
    countdown(true);
    field.step({release});
    require(!field.observe_presentation(1, presentation_view(field, 1, false)).visible_for_presentation() &&
            field.checksum() == checksum && trailing.report().at("rider_contacts") == 2 &&
            leading.report().at("rider_contacts") == 1,
            "An off-camera presentation changed contact or restart retained remote history");
    field.restart();
    while (field.tick() < release - 1) field.step({field.tick()});
    const auto before_drop = field.observe_presentation(1, presentation_view(field, 1, true)).presented_board();
    field.step({field.tick(), 2});
    const auto& dropped = field.observe_presentation(1, presentation_view(field, 1, false));
    require(field.disconnected(1) && !field.disconnected(0) && dropped.visible_for_presentation() &&
            dropped.presented_board().position == before_drop.position &&
            dropped.presented_board().rotation == before_drop.rotation,
            "A departed actor still updated its presentation caches");
    require(trailing.frame().velocity == launch && trailing.report().at("rider_contacts") == 0,
            "Disconnected snapshot still collided at release");
}

void network_handicap(const char* directory, const Catalog& catalog) {
    FieldHandicap field(20, 20);
    field.include(100);
    require(!field.speed(100), "A tied field must preserve the board's reference speed");
    field.include(170);
    require(field.speed(100) == 0 && field.speed(130) == 10 && field.speed(170) == 20,
            "Human catch-up used an AI route weight or exceeded sixty metres");

    Workspace overlay(std::filesystem::temp_directory_path() / "network-handicap");
    const auto characters = overlay.root / "data/characters";
    const auto course = overlay.root / "data/levels/village/tracks/easy";
    std::filesystem::create_directories(characters);
    std::filesystem::create_directories(course);
    std::ofstream(course / "object_data.txt") <<
        "Player_Start_Location { loc={731,0,225}; };"
        "Player_Start_Location { loc={735,0,205}; };"
        "Start_Point { loc={731,0,240}; }; Finish_Point { loc={731,0,1100}; };";
    const auto run = [&](unsigned slowdown, bool alone) {
        std::ofstream(characters / "handicap_cnf.txt") << "max_slowdown_human = " << slowdown << ";";
        const Installation game(directory, {overlay.root});
        LobbyState lobby{{catalog.edition, "data/levels/village/tracks/easy/resource_config.txt", "night", 2, 1, 500}, {}, 0};
        for (const auto* name : {"Leading", "Trailing"})
            lobby.seats.push_back({{name, "data/characters/akiko/plrcnf.txt", "data/boards/board_1/boardcnf.txt"}, true});
        auto local = local_ride(game, lobby);
        NetworkField race(game, lobby, local);
        while (race.tick() < 375) race.step({race.tick(), std::uint8_t(alone ? 2 : 0)});
        return local.frame().speed;
    };
    require(run(10, false) < run(0, false), "Leading network rider ignored the configured human slowdown");
    require(run(10, true) == run(0, true), "Disconnected rider still affected catch-up");
}

void finish_awards(const char* directory, const Catalog& catalog) {
    Workspace overlay(std::filesystem::temp_directory_path() / "network-awards");
    const auto folder = overlay.root / "data/levels/village/tracks/easy";
    std::filesystem::create_directories(folder);
    // The last pair starts closest to the finish. Separate riders laterally
    // so contacts do not decide the order within a pair.
    {
        std::ofstream course(folder / "object_data.txt");
        for (unsigned lane = 0; lane < 8; ++lane)
            course << "Player_Start_Location { loc={" << 724 + 2 * lane << ",0," << 222 + lane / 2 << "}; };";
        course << "Start_Point { loc={731,0,225.1}; }; Finish_Point { loc={731,0,226.3}; };";
    }
    const Installation game(directory, {overlay.root});
    LobbyState lobby{{catalog.edition, "data/levels/village/tracks/easy/resource_config.txt", "night", 8, 2, 500}, {}, 0};
    for (unsigned lane = 0; lane < 8; ++lane)
        lobby.seats.push_back({{"Rider " + std::to_string(lane), "data/characters/akiko/plrcnf.txt",
                                "data/boards/board_1/boardcnf.txt"}, true});
    auto local = local_ride(game, lobby);
    NetworkField field(game, lobby, local);
    constexpr std::array awards{10, 6, 4, 3, 2, 1, 0, 0};
    unsigned winner = 0, winning_input = 0;
    for (unsigned round = 0; round < 3; ++round) {
        if (round) field.restart();
        // Drop the winner after crossing, before the rematch starts, and
        // finally on the exact input that would have carried it across.
        std::uint8_t disconnected = round == 1 ? 1u << winner : 0;
        std::vector<unsigned> arrivals;
        while (!field.finished()) {
            if (round == 2 && field.tick() == winning_input) disconnected = 1u << winner;
            field.step({field.tick(), disconnected});
            for (unsigned lane = 0; lane < field.size(); ++lane) {
                const auto& frame = field.rider(lane).frame();
                if (frame.phase == RacePhase::finished && frame.tick == field.tick())
                    arrivals.push_back(lane);
            }
            if (!round && !disconnected && !arrivals.empty()) {
                winner = arrivals.front();
                winning_input = field.tick() - 1;
                disconnected = 1u << winner;
            }
        }
        require(arrivals.size() == (round ? 7u : 8u) && arrivals.front() != 0,
                "Short race did not finish out of lane order");
        const auto result = field.report();
        const auto& rows = result.at("riders");
        for (unsigned place = 0; place < arrivals.size(); ++place) {
            const auto& row = rows.at(place);
            require(row.at("lane") == arrivals[place] && row.at("place") == place + 1 &&
                    row.at("points") == awards[place], "Finish order or network award changed");
            if (!arrivals[place]) require(field.rank() == place + 1, "Local rank disagrees with finish order");
        }
        if (!round) {
            require(rows.front().at("disconnected") && rows.front().at("status") == "finished" &&
                    rows.front().at("points") == 10, "Disconnect cancelled the winner's finish");
        } else {
            const auto& dnf = rows.back();
            require(dnf.at("lane") == winner && dnf.at("disconnected") && dnf.at("status") == "dnf" &&
                    dnf.at("tick") == (round == 1 ? 0u : winning_input) && dnf.at("place").is_null() &&
                    dnf.at("points") == 0, "Disconnect let a rider finish before its input was processed");
        }
    }
}

void checkpoint_and_tied_outcomes(const char* directory, const Catalog& catalog) {
    Workspace overlay(std::filesystem::temp_directory_path() / "network-tied-outcomes");
    const auto folder = overlay.root / "data/levels/village/tracks/easy";
    std::filesystem::create_directories(folder);
    // Lane zero misses the checkpoint. Lanes one and two tie. The fourth
    // rider starts past the finish plane and is still racing at their finish.
    std::ofstream(folder / "object_data.txt") <<
        "Player_Start_Location { loc={741,0,225}; };"
        "Player_Start_Location { loc={731,0,224}; };"
        "Player_Start_Location { loc={731,0,224}; };"
        "Player_Start_Location { loc={735,0,248}; };"
        "Start_Point { loc={731,0,224.1}; }; Check_Point_1 { loc={731,0,224.6}; };"
        "Finish_Point { loc={731,0,226.3}; };";
    const Installation game(directory, {overlay.root});
    LobbyState lobby{{catalog.edition, "data/levels/village/tracks/easy/resource_config.txt", "night", 4, 1, 500}, {}, 2};
    for (const auto* name : {"Missed gate", "First lane", "Second lane", "Past finish"})
        lobby.seats.push_back({{name, "data/characters/akiko/plrcnf.txt", "data/boards/board_1/boardcnf.txt"}, true});
    constexpr unsigned racing = 3;
    auto other_lobby = lobby;
    other_lobby.local_lane = racing;
    auto local = local_ride(game, lobby);
    auto other = local_ride(game, other_lobby);
    NetworkField field(game, lobby, local), peer(game, other_lobby, other);
    while (!field.finished() &&
           !(field.rider(0).frame().crossed_finish() && field.rider(1).frame().crossed_finish() &&
             local.frame().crossed_finish())) {
        const FieldTick input{field.tick()};
        field.step(input);
        peer.step(input);
    }
    require(!field.finished() && !other.frame().terminal() &&
            field.checksum() == peer.checksum(), "Early results closed the field or diverged across peers");
    for (unsigned lane = 0; lane < racing; ++lane)
        require(peer.snapshot(lane).ready() && peer.snapshot(lane).body().position.z < other.frame().position.z,
                "A finished rider's predicted position was not behind the still-racing local rider");
    require(peer.rank() == 1, "Finish outcomes overtook the local rider in the live place");
    const auto posted = field.report();
    const auto& rows = posted.at("riders");
    const auto& first = rows.at(0);
    const auto& second = rows.at(1);
    const auto& missed = rows.at(2);
    require(first.at("lane") == 1 && second.at("lane") == 2 && first.at("tick") == second.at("tick") &&
            first.at("place") == 1 && second.at("place") == 2 && first.at("points") == 10 &&
            second.at("points") == 6 && field.rank() == 2,
            "Simultaneous valid finishes did not award both places in lane order");
    require(missed.at("lane") == 0 && missed.at("phase") == "missed_checkpoint" &&
            missed.at("status") == "dnf" && missed.at("place").is_null() && missed.at("points") == 0 &&
            missed.at("disconnected") == false, "A missed checkpoint was treated as a finish or a disconnect");

    std::array<glm::vec3, racing> crossing{}, previous_sample{};
    for (unsigned lane = 0; lane < racing; ++lane) crossing[lane] = field.rider(lane).frame().position;
    bool sampled = false;
    for (unsigned tick = 0; tick < 16; ++tick) {
        require(!field.finished() && !peer.finished(), "Active rider did not leave time to coast");
        FieldTick input{field.tick()};
        for (unsigned lane = 0; lane < racing; ++lane)
            input.inputs[lane].keys = {.left = true, .backward = true, .jump = true};
        const bool deliver = input.tick % 7 == 1;
        std::array<glm::vec3, racing> sample{};
        if (deliver) {
            for (unsigned lane = 0; lane < racing; ++lane)
                sample[lane] = field.rider(lane).frame().display_position();
        }
        field.step(input);
        for (unsigned lane = 0; lane < racing; ++lane) input.inputs[lane].recover = true;
        peer.step(input);
        require(field.checksum() == peer.checksum(), "A local perspective or finish return changed the field");
        if (deliver && sampled) {
            for (unsigned lane = 0; lane < racing; ++lane) {
                const auto& snapshot = field.snapshot(lane);
                const auto velocity = (sample[lane] - previous_sample[lane]) / .07f;
                require(snapshot.ready() && glm::length(snapshot.estimated_velocity() - velocity) < .001f,
                        "Remote prediction stopped receiving the finishing rider's new poses");
            }
        }
        if (deliver) {
            sampled = true;
            previous_sample = sample;
        }
    }
    const auto coasting = field.report();
    const auto& after = coasting.at("riders");
    // The two riders from the shared start continue to overlap during
    // runout. Each must still hit the other's predicted pose.
    for (unsigned place : {0u, 1u})
        require(after.at(place).at("rider_contacts").get<unsigned>() >
                    rows.at(place).at("rider_contacts").get<unsigned>(),
                "A connected finisher stopped colliding with another finisher");
    for (unsigned lane = 0; lane < racing; ++lane) {
        require(field.rider(lane).frame().position != crossing[lane],
                "A connected local or remote rider froze after crossing");
        for (const char* key : {"tick", "elapsed", "results", "gate_ticks", "place", "points", "phase"})
            require(after.at(lane).at(key) == rows.at(lane).at(key),
                    "Ride-out changed a posted time, outcome or award");
    }

    const auto dropped_position = field.rider(1).frame().position;
    const auto dropped_sample = field.snapshot(1).body().position;
    const FieldTick drop{field.tick(), 1u << 1};
    field.step(drop);
    peer.step(drop);
    require(!field.finished() && field.checksum() == peer.checksum() &&
            field.rider(1).frame().position == dropped_position && field.snapshot(1).body().position == dropped_sample,
            "A dropped finisher kept moving or ended the round");
    const FieldTick close{field.tick(), (1u << 1) | (1u << racing)};
    field.step(close);
    peer.step(close);
    const auto done = field.report();
    require(field.finished() && field.checksum() == peer.checksum() &&
            done.at("riders").at(0).at("points") == 10 && done.at("riders").at(0).at("disconnected") == true,
            "Round completion or an already-earned disconnected finish changed");
    const auto checksum = field.checksum();
    field.step({field.tick(), close.disconnected});
    require(field.checksum() == checksum && field.report() == done, "Ride-out continued beyond the last admitted step");
}

void runout_controls(const char* directory, const Catalog& catalog) {
    Workspace overlay(std::filesystem::temp_directory_path() / "network-runout-controls");
    const auto folder = overlay.root / "data/levels/village/tracks/easy";
    std::filesystem::create_directories(folder);
    std::ofstream(folder / "object_data.txt") <<
        "Player_Start_Location { loc={731,0,224}; };"
        "Player_Start_Location { loc={735,0,248}; };"
        "Start_Point { loc={731,0,224.1}; }; Finish_Point { loc={731,0,229}; };";
    const Installation game(directory, {overlay.root});
    LobbyState lobby{{catalog.edition, "data/levels/village/tracks/easy/resource_config.txt", "night", 2, 1, 600}, {}, 0};
    for (const auto* name : {"Charging", "Past finish"})
        lobby.seats.push_back({{name, "data/characters/akiko/plrcnf.txt", "data/boards/board_1/boardcnf.txt"}, true});
    auto local = local_ride(game, lobby);
    NetworkField field(game, lobby, local);
    while (!field.finished() && !local.frame().terminal()) {
        FieldTick input{field.tick()};
        input.inputs[0].keys.jump = true;
        field.step(input);
    }
    const auto crossing = local.frame();
    require(crossing.phase == RacePhase::finished && crossing.control_state == 3 && crossing.animation_state == 3 &&
                crossing.jump_load > 0 && !field.finished(),
            "Finisher did not cross while charging a jump");

    // Keep Jump held, but change the raw axes/device after crossing.
    // Finish forces release, with the joystick's charge rate and both raw
    // axes still selecting the takeoff offsets.
    FieldTick input{field.tick()};
    input.inputs[0] = {{.jump = true, .stick = StickAxes{-32768, 32767}}, true};
    const auto recoveries = local.recovery_count();
    field.step(input);
    const auto& runout = local.frame();
    require(runout.control_state == 5 && runout.spin_load == -.011f &&
                runout.flip_load == (crossing.reversed ? -.011f : .011f),
            "Finish did not release the charge with the current joystick axes");
    require(runout.tick == crossing.tick && runout.results == crossing.results && local.recovery_count() == recoveries,
            "Runout controls moved the posted finish or returned the finisher to the start");
}

void play(const Installation& game, const Catalog& catalog, unsigned count) {
    const unsigned last = count - 1;
    const auto dropped = std::uint8_t(1u << last);
    const auto everyone = std::uint8_t((1u << count) - 1);
    LobbyState host{{catalog.edition, "data/levels/village/tracks/easy/resource_config.txt", "night", count, 1, 1160}, {}, 0};
    for (unsigned lane = 0; lane < count; ++lane) {
        host.seats.push_back({{"Rider " + std::to_string(lane), catalog.characters.at(lane % playable_riders.size()),
                               catalog.boards.at(lane % catalog.boards.size())}, true});
    }
    host.seats.back().rider.goofy = true;
    auto guest = host;
    guest.local_lane = last;
    auto first = local_ride(game, host);
    auto final = local_ride(game, guest);
    NetworkField a(game, host, first), b(game, guest, final);
    require(&a.rider(0) == &first && &b.rider(last) == &final, "Local rider in wrong grid slot");
    require(&a.rider(last).terrain() == &first.terrain(), "Riders have different courses");
    require(a.rider(last).frame().reversed && b.rider(last).frame().reversed &&
            !a.rider(0).frame().reversed, "Starting stance was not per rider");
    const auto initial = a.checksum();
    require(initial == b.checksum() && a.report() == b.report(), "Local lane changed grid state");
    reject(a, {1});
    if (count < max_race_players) reject(a, {0, std::uint8_t(1u << count)});

    constexpr unsigned recover = 1080, drop = 1120;
    constexpr unsigned reset_delivery = 1086, first_after_reset = 1093, paired_after_reset = 1100;
    const auto require_cold = [&] {
        const auto& remote = a.snapshot(last);
        require(!remote.has_sample() && !remote.ready() && remote.visible_for_presentation() &&
                remote.presented_helpers().pose.first.first.phase == .5f,
                "The new remote actor did not seed the neutral helpers independently of delivery");
    };
    require_cold();
    const auto controls = [&](unsigned tick) {
        FieldTick input{tick};
        for (unsigned lane = 0; lane < count; ++lane) {
            const unsigned push = 340 + 100 * lane;
            input.inputs[lane].keys = {.left = lane % 2 == 0 && tick >= push + 80,
                                       .right = lane % 2 != 0 && tick >= push + 80,
                                       .forward = tick >= push && tick < push + 80};
        }
        input.inputs[last].recover = tick == recover || tick >= drop;
        if (tick >= drop) input.disconnected = dropped;
        return input;
    };

    nlohmann::json frozen;
    glm::vec3 first_display_origin{};
    unsigned resets_before_return = 0;
    for (unsigned tick = 0; tick < host.rules.ticks; ++tick) {
        require(!a.finished() && !b.finished(), "Race ended before time limit");
        if (tick == drop) frozen = final.report();
        // A fall or safety-path return earlier in the run also resets the clock.
        if (tick == recover) resets_before_return = a.snapshot(last).resets();
        const auto input = controls(tick);
        a.step(input);
        b.step(input);
        if (a.checksum() != b.checksum())
            throw std::logic_error("Simulations diverged across local lanes after input tick " + std::to_string(tick));
        if (tick == 0) {
            reject(a, input);
            first_display_origin = a.rider(last).frame().display_position();
            const auto& cold = a.observe_presentation(last, presentation_view(a, last, false));
            require(!cold.has_sample() && cold.visible_for_presentation() &&
                    cold.helpers_before().pose.first.first.phase == .5f,
                    "An unpaired frame lost the constructor helpers or used the view to cull the actor");
        }
        const auto& remote = a.snapshot(last);
        if (tick <= 8)
            require(remote.ready() == (tick == 8), "Contact needs both start samples delivered on ticks 1 and 8");
        if (tick == 1) {
            const auto& first_pose = a.observe_presentation(last, presentation_view(a, last, false));
            require(first_pose.has_sample() && first_pose.visible_for_presentation() &&
                    first_pose.body().position == first_display_origin,
                    "The first visible pose did not use the previous tick's unpaired sample");
        }
        if (tick == 8 || tick == 9)
            require(a.observe_presentation(last, presentation_view(a, last, tick == 9)).visible_for_presentation() ==
                    (tick == 9), "Remote presentation ignored the selected observer");
        // The changed generation sent at 1085 invalidates both timestamps.
        // The next arrival can refresh the drawing before the cone/contact pair is ready.
        if (tick >= recover && tick <= paired_after_reset) {
            const bool invalidated = tick >= reset_delivery;
            if (remote.resets() != resets_before_return + invalidated ||
                remote.ready() != (!invalidated || tick == paired_after_reset))
                throw std::logic_error("Unexpected recovery contact state at tick " + std::to_string(tick));
            if (tick >= reset_delivery - 1) {
                const auto& displayed = a.observe_presentation(last, presentation_view(a, last, invalidated));
                require(displayed.has_sample() == (!invalidated || tick >= first_after_reset) &&
                        displayed.visible_for_presentation() == (tick == paired_after_reset),
                        "A recovery changed the cone latch or delayed the first fresh pose until contact readiness");
            }
        }
        if (tick == 340)
            require(first.frame().released && final.frame().released, "Network countdown staggered the last rider");
        if (tick == drop) {
            require(a.disconnected(last) && !a.disconnected(0) && b.rank() == count,
                    "Dropped human still competing for position");
            reject(a, {tick + 1});
        }
    }
    const auto result = a.report();
    require(a.finished() && b.finished() && a.tick() == host.rules.ticks && result == b.report(),
            "Time limit or standings depend on the local player");
    require(frozen == final.report() && final.frame().tick == drop && first.frame().tick == a.tick(),
            "Disconnected lane advanced or live lane froze");
    const auto& rows = result.at("riders");
    require(rows.size() == count && rows.at(last).at("manual_recoveries") == 1 &&
            rows.at(0).at("manual_recoveries") == 0, "Recovery was not confined to its lane");
    for (unsigned lane = 0; lane < count; ++lane) {
        const auto& row = rows.at(lane);
        require(row.at("lane") == lane && row.at("name") == host.seats[lane].rider.name &&
                row.at("disconnected") == (lane == last), "Results lost lane identity");
        require(row.at("status") == "dnf" && row.at("place").is_null() && row.at("points") == 0,
                "Unfinished player awarded a place or points");
        require(row.at("phase") == "running" && row.at("gate_ticks").at(0) == rows.at(0).at("gate_ticks").at(0),
                "Start crossing not shared across the grid");
    }
    a.step(controls(a.tick()));
    require(a.report() == result, "Race advanced past time limit");

    a.restart();
    b.restart();
    require(a.checksum() == initial && b.checksum() == initial && !a.disconnected(last),
            "Rematch retained a disconnect or motion");
    require_cold();
    for (unsigned tick = 0; tick <= recover; ++tick) {
        auto input = controls(tick);
        a.step(input);
        input.inputs[last].recover = false;
        b.step(input);
    }
    require(a.rider(last).frame().position != b.rider(last).frame().position && a.checksum() != b.checksum(),
            "Different human input produced no detectable change");
    require(first.frame().position == b.rider(0).frame().position, "Recovery affected a different lane");
    b.step({b.tick(), everyone});
    require(b.finished() && b.tick() < host.rules.ticks && final.frame().tick == recover + 1,
            "Race failed to end immediately when everyone left");
    for (unsigned tick = recover + 1; tick < host.rules.ticks; ++tick) a.step(controls(tick));
    require(a.report() == result, "Same inputs after restart changed results");
}
} // namespace

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        const Installation game(argv[i]);
        const auto catalog = inspect_installation(game);
        close_grid(argv[i], catalog);
        network_handicap(argv[i], catalog);
        finish_awards(argv[i], catalog);
        checkpoint_and_tied_outcomes(argv[i], catalog);
        runout_controls(argv[i], catalog);
        play(game, catalog, 2);
        play(game, catalog, 8);
    }
}
