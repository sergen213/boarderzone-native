#include "loopback_probe.hpp"
#include "diagnostic_pilot.hpp"
#include "network_field.hpp"
#include "network_session.hpp"
#include "trajectory.hpp"
#include <chrono>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <thread>

namespace boarder {
namespace {
void until(const char* stage, auto complete) {
    if (complete()) return;
    using namespace std::chrono_literals;
    const auto deadline = std::chrono::steady_clock::now() + 10s;
    do {
        std::this_thread::sleep_for(1ms);
        if (complete()) return;
    } while (std::chrono::steady_clock::now() < deadline);
    throw std::runtime_error(std::string("Loopback race timed out: ") + stage);
}

RiderInput controls(DiagnosticPilot& pilot, unsigned tick, const LiveRide& ride) {
    if (ride.frame().terminal()) return {};
    const auto command = pilot.steer(tick, ride.frame());
    return {command.keys, command.recover};
}

void advance(NetworkSession& session, NetworkField& field, const FieldTick& sent) {
    std::optional<FieldTick> received;
    until("waiting for rider inputs", [&] {
        received = session.advance();
        return received.has_value();
    });
    if (received->disconnected || received->tick != sent.tick || received->inputs != sent.inputs)
        throw std::runtime_error("Loopback rider disconnected or inputs changed at tick " + std::to_string(sent.tick));
    field.step(*received);
}
} // namespace

nlohmann::json check_loopback_race(const Installation& game) {
    NetworkOptions options;
    options.address = "127.0.0.1";
    options.port = 0;
    options.host = true;
    options.advertise = false;
    options.rider = {"Host", "data/characters/akiko/plrcnf.txt", "data/boards/board_1/boardcnf.txt"};
    options.rules = {game_edition(game), "data/levels/village/tracks/easy/resource_config.txt", "night", 2, 1, 22000};
    NetworkSession host(game, options);
    options.host = false;
    options.port = host.port();
    options.rider.name = "Guest";
    NetworkSession guest(game, options);
    const auto& rules = options.rules;
    const auto& rider = options.rider;
    const auto pump = [&] { host.poll_lobby(); guest.poll_lobby(); };
    host.ready(true);
    until("joining lobby", [&] { pump(); return !guest.lobby().seats.empty(); });
    guest.ready(true);
    until("ready signals", [&] { pump(); return host.can_start(); });
    host.start();
    until("loading signal", [&] { return host.poll_lobby() && guest.poll_lobby(); });
    if (host.lobby().local_lane != 0 || guest.lobby().local_lane != 1 || host.lobby().seats.size() != 2 ||
        host.lobby().seats != guest.lobby().seats || host.lobby().rules != rules || guest.lobby().rules != rules)
        throw std::runtime_error("Loopback riders disagree on starting grid or race rules");

    const auto line = read_trajectory(game.require(course_content_directory(rules.course) + "replays/guide.dat"));
    DiagnosticPilot host_pilot(line), guest_pilot(line);
    LiveRide host_ride(game, rules.course, rider.player, rider.board, rules.weather);
    LiveRide guest_ride(game, rules.course, rider.player, rider.board, rules.weather);
    NetworkField home(game, host.lobby(), host_ride), away(game, guest.lobby(), guest_ride);
    unsigned checks = 0;
    const auto synchronize = [&](auto send) {
        const auto first = home.checksum(), second = away.checksum();
        if (first != second)
            throw std::runtime_error("Loopback simulations diverged at tick " + std::to_string(home.tick()));
        (host.*send)(first);
        (guest.*send)(second);
        ++checks;
    };
    synchronize(&NetworkSession::loaded);
    until("synchronized countdown", [&] { return host.racing() && guest.racing(); });

    // Submit one tick at a time so each pilot sees its own latest physical state.
    for (unsigned tick = 0; tick < rules.ticks && !home.finished(); ++tick) {
        FieldTick sent{tick};
        sent.inputs[0] = controls(host_pilot, tick, host_ride);
        sent.inputs[1] = controls(guest_pilot, tick, guest_ride);
        host.submit(sent.inputs[0]);
        guest.submit(sent.inputs[1]);
        advance(host, home, sent);
        advance(guest, away, sent);
        if (home.tick() != tick + 1 || away.tick() != home.tick() || home.finished() != away.finished())
            throw std::runtime_error("Loopback race clocks disagree at tick " + std::to_string(tick));
        if (!home.finished() && home.tick() % NetworkSession::check_interval == 0)
            synchronize(&NetworkSession::check);
    }
    for (unsigned lane = 0; lane < 2; ++lane) {
        const auto& frame = home.rider(lane).frame();
        const auto& times = frame.results;
        if (frame.phase != RacePhase::finished || frame.checkpoints != 2 ||
            !(0 < times[0] && times[0] < times[1] && times[1] < times[2] && times[2] == frame.elapsed))
            throw std::runtime_error("Loopback lane " + std::to_string(lane) + " did not finish through both splits");
    }
    synchronize(&NetworkSession::finish);
    until("result confirmation", [&] { return host.confirmed() && guest.confirmed(); });
    if (!host.has_opponent() || !guest.has_opponent())
        throw std::runtime_error("Loopback rider disconnected during confirmation");
    auto report = home.report();
    if (report != away.report()) throw std::runtime_error("Loopback results disagree between peers");
    auto& results = report.at("riders");
    for (const auto& row : results) {
        const auto rank = row.at("lane") == 0 ? home.rank() : away.rank();
        if (row.at("place") != rank) throw std::runtime_error("Loopback rider rank disagrees with standings");
    }
    return {{"status", "PASS"}, {"course", rules.course}, {"weather", rules.weather},
            {"transport", "TCP/127.0.0.1"}, {"peers", home.size()}, {"ticks", home.tick()},
            {"checksums_checked", checks}, {"confirmed", true}, {"results", std::move(results)}};
}
} // namespace boarder
