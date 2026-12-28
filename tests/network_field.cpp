#include "network_field.hpp"
#include "race_field.hpp"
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
    const auto countdown = [&] {
        while (!trailing.frame().released && !field.finished()) {
            require(trailing.frame().velocity == launch, "Remote touched a rider held at the start");
            field.step({field.tick()});
        }
        require(trailing.frame().released && leading.frame().released, "Close grid did not release");
    };
    countdown();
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
    countdown();
    field.step({release});
    require(field.checksum() == checksum, "Restart retained remote sample history");
    field.restart();
    while (field.tick() < release - 1) field.step({field.tick()});
    field.step({field.tick(), 2});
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
    unsigned winner = 0;
    for (unsigned round = 0; round < 2; ++round) {
        if (round) field.restart();
        // Drop the first finisher after crossing, then race the rematch
        // without that lane. It keeps its first award but earns no new one.
        std::uint8_t disconnected = round ? 1u << winner : 0;
        std::vector<unsigned> arrivals;
        while (!field.finished()) {
            field.step({field.tick(), disconnected});
            for (unsigned lane = 0; lane < field.size(); ++lane) {
                const auto& frame = field.rider(lane).frame();
                if (frame.phase == RacePhase::finished && frame.tick == field.tick())
                    arrivals.push_back(lane);
            }
            if (!round && !arrivals.empty()) {
                winner = arrivals.front();
                disconnected = 1u << winner;
            }
        }
        require(arrivals.size() == 8u - round && arrivals.front() != 0, "Short race did not finish out of lane order");
        const auto result = field.report();
        const auto& rows = result.at("riders");
        for (unsigned place = 0; place < arrivals.size(); ++place) {
            const auto& row = rows.at(place);
            require(row.at("lane") == arrivals[place] && row.at("place") == place + 1 &&
                    row.at("points") == awards[place], "Finish order or network award changed");
            if (!arrivals[place]) require(field.rank() == place + 1, "Local rank disagrees with finish order");
        }
        if (!round) {
            require(rows.front().at("disconnected") && rows.front().at("points") == 10,
                    "Disconnect cancelled the winner's finish");
        } else {
            require(rows.back().at("lane") == winner && rows.back().at("place").is_null() && rows.back().at("points") == 0,
                    "Absent rider kept a place or points on rematch");
        }
    }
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
        if (tick == 0) reject(a, input);
        const auto& remote = a.snapshot(last);
        if (tick <= 8)
            require(remote.ready() == (tick == 8), "Contact needs both start samples delivered on ticks 1 and 8");
        // The changed generation sent at 1085 invalidates both timestamps
        // on delivery. It cannot count as the first fresh sample.
        if (tick >= recover && tick <= 1100) {
            if (remote.resets() != resets_before_return + (tick >= 1086) ||
                remote.ready() != (tick < 1086 || tick == 1100))
                throw std::logic_error("Unexpected recovery contact state at tick " + std::to_string(tick));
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
        play(game, catalog, 2);
        play(game, catalog, 8);
    }
}
