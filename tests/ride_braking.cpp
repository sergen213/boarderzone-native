#include "ride_schedules.hpp"
#include "diagnostic_pilot.hpp"
#include "installation.hpp"
#include "trajectory.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <stdexcept>
#include <vector>

namespace boarder::schedules {
nlohmann::json braking(const Installation& game) {
    using nlohmann::json;
    const auto line = read_trajectory(game.require("data/levels/village/tracks/easy/replays/replay_0.dat"));
    LiveRide ride(game, easy, akiko, board, "night");
    DiagnosticPilot carve_pilot(line);
    constexpr unsigned carve_limit = 8500;
    struct Sample { glm::vec3 position; float speed; };
    std::vector<Sample> path;
    path.reserve(carve_limit);
    const auto turned = compare("Village Easy carve", ride, carve_limit,
        [&](unsigned tick, const LiveRide& current) -> Command {
            const auto input = carve_pilot.steer(tick, current.frame());
            return {input.keys, input.recover};
        }, [&](unsigned, const LiveRide& current) {
            path.push_back({current.frame().position, current.frame().speed});
        });
    const auto& movement = turned.at("movement");
    const auto& carve = movement.at("tightest_carve");
    if (carve.is_null()) throw std::runtime_error("Village Easy guide produced no measured grounded carve");
    const auto start = carve.at("start_tick").get<unsigned>();
    const auto end = carve.at("end_tick").get<unsigned>();
    if (end >= path.size() || end < start || end - start != 50)
        throw std::runtime_error("Village Easy carve did not span a half-second of movement");
    const auto a = glm::dvec3(path[start].position);
    const auto b = glm::dvec3(path[start + 25].position);
    const auto c = glm::dvec3(path[end].position);
    const auto u = b - a, v = c - b;
    const double area2 = std::abs(u.x * v.z - u.z * v.x);
    const double radius = std::hypot(u.x, u.z) * std::hypot(v.x, v.z) *
                          std::hypot(c.x - a.x, c.z - a.z) / (2 * area2);
    const auto loss = path[start].speed - path[end].speed;
    if (!std::isfinite(radius) || std::abs(radius - carve.at("radius_xz").get<double>()) > 1e-9 ||
        loss != carve.at("speed_loss").get<float>())
        throw std::runtime_error("Village Easy carve report disagrees with its trajectory or signed speed loss");

    const auto& thresholds = movement.at("speed_thresholds");
    const double to_five = thresholds.at(0).at("seconds_from_release").get<double>();
    const double to_ten = thresholds.at(1).at("seconds_from_release").get<double>();
    if (!(to_five > 0 && to_ten > to_five))
        throw std::runtime_error("Village Easy did not accelerate through 5 and 10 units/s after release");

    // Follow the steering line to the start, then hold Left + Backward +
    // Cant. Measure the stop from positions, independently of the report.
    constexpr unsigned request_tick = 410;
    DiagnosticPilot approach(line);
    std::optional<unsigned> release_tick;
    unsigned slow = 0;
    float entry_speed = 0, release_speed = 0, post_release_peak = 0;
    glm::dvec3 previous{};
    double travel = 0, distance = 0;
    const auto slowed = compare("Village Easy brake and release", ride, 1600,
        [&](unsigned tick, const LiveRide& current) -> Command {
            const auto& frame = current.frame();
            if (tick < request_tick) {
                const auto input = approach.steer(tick, frame);
                return {input.keys, input.recover};
            }
            if (tick == request_tick) {
                entry_speed = frame.speed;
                previous = frame.position;
            }
            if (release_tick) return {};
            return {{.left = true, .backward = true, .cant = true}};
        }, [&](unsigned tick, const LiveRide& current) {
            const auto& frame = current.frame();
            if (release_tick) {
                post_release_peak = std::max(post_release_peak, frame.speed);
                return;
            }
            if (tick < request_tick) return;
            const auto position = glm::dvec3(frame.position);
            const auto delta = position - previous;
            travel += std::hypot(delta.x, delta.y, delta.z);
            previous = position;
            slow = !frame.airborne && !frame.falling && frame.speed <= .5f ? slow + 1 : 0;
            if (slow == 1) distance = travel;
            if (slow == 25) {
                release_tick = tick + 1;
                release_speed = post_release_peak = frame.speed;
            }
        });
    const auto& stop = slowed.at("movement").at("first_braking_stop");
    if (!release_tick || stop.is_null())
        throw std::runtime_error("Village Easy did not confirm a grounded stop while Backward was held");
    if (entry_speed < 10 || stop.at("brake_tick") != request_tick || stop.at("confirmed_tick") != *release_tick - 1 ||
        stop.at("stopped_tick").get<unsigned>() + 25 != *release_tick ||
        distance <= 0 || std::abs(stop.at("distance").get<double>() - distance) > 1e-8 ||
        !(post_release_peak > release_speed))
        throw std::runtime_error("Village Easy braking onset, stopping distance, confirmation or release acceleration was not observed");
    return {{"speed_thresholds", thresholds}, {"carve", carve}, {"stop", stop}, {"brake_entry_speed", entry_speed},
            {"release_tick", *release_tick}, {"release_speed", release_speed}, {"post_release_peak_speed", post_release_peak}};
}
} // namespace boarder::schedules
