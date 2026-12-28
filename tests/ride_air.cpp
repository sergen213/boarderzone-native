#include "ride_schedules.hpp"

#include <cmath>
#include <stdexcept>

namespace boarder::schedules {
namespace {
using nlohmann::json;

struct Flight {
    unsigned takeoff, landing;
    double seconds, distance;
    float landing_speed;
    bool transferred;
};

bool matches(const json& actual, Flight expected) {
    return actual.is_object() && actual.at("takeoff_tick") == expected.takeoff &&
           actual.at("landing_tick") == expected.landing && actual.at("seconds") == expected.seconds &&
           std::abs(actual.at("distance_xz").get<double>() - expected.distance) < 1e-6 &&
           actual.at("landing_speed") == expected.landing_speed && actual.at("jump_transfer") == expected.transferred;
}
} // namespace

nlohmann::json air(const Installation& game) {
    LiveRide ride(game, "data/levels/village/ramp/resource_config.txt", akiko, board, "night");
    constexpr unsigned press = 564, release = 639, finish = 2193;
    // US original post-step contact and velocity; ticks are zero-based input polls.
    constexpr Flight passive{581, 618, .37, 4.826035377830168, 21.758554458618164f, false};
    constexpr Flight charged{641, 736, .95, 16.4287540679284, 29.190338134765625f, true};
    constexpr Flight longest{1040, 1279, 2.39, 46.027693890005295, 23.17848777770996f, false};
    json passive_flight;
    unsigned transfer_tick = 0;
    const auto result = compare("Village Ramp air", ride, finish, [=](unsigned tick, const LiveRide&) {
        return Command{.actions = {.jump = tick >= press && tick < release}};
    }, [&](unsigned tick, const LiveRide& reference) {
        const auto& frame = reference.frame();
        switch (tick) {
        case passive.takeoff - 1:
        case charged.takeoff - 1:
            if (frame.airborne) throw std::runtime_error("Village Ramp lost contact before takeoff");
            break;
        case passive.takeoff:
        case charged.takeoff:
            if (!frame.airborne) throw std::runtime_error("Village Ramp missed the original takeoff tick");
            break;
        case passive.landing: {
            const auto report = reference.report();
            const auto& movement = report.at("movement");
            passive_flight = movement.at("longest_flight");
            if (frame.airborne || movement.at("complete_flights") != 1 || report.at("jumps") != 0 ||
                !movement.at("longest_jump").is_null() || !matches(passive_flight, passive))
                throw std::runtime_error("Holding Jump changed the original passive flight measurement");
            break;
        }
        case release + 3:
            if (!frame.airborne || reference.report().at("jumps") != 0)
                throw std::runtime_error("Village Ramp transferred the impulse early");
            break;
        case release + 4:
            if (!frame.airborne || reference.report().at("jumps") != 1)
                throw std::runtime_error("Village Ramp missed the in-flight impulse transfer");
            transfer_tick = tick;
            break;
        case charged.landing - 1: {
            const auto report = reference.report();
            const auto& movement = report.at("movement");
            if (!frame.airborne || movement.at("complete_flights") != 1 || !movement.at("longest_jump").is_null())
                throw std::runtime_error("Village Ramp recorded a jump before landing");
            break;
        }
        case charged.landing: {
            const auto report = reference.report();
            const auto& movement = report.at("movement");
            if (frame.airborne || frame.tick != tick + 1 || movement.at("complete_flights") != 2 ||
                !matches(movement.at("longest_jump"), charged))
                throw std::runtime_error("Village Ramp charged jump did not match original contact and landing speed");
            break;
        }
        default:
            break;
        }
    });

    const auto& movement = result.at("movement");
    if (!matches(movement.at("longest_flight"), longest) || !matches(movement.at("longest_jump"), charged))
        throw std::runtime_error("Village Ramp did not keep the longest passive flight separate from the charged jump");
    const auto& hits = result.at("hits");
    if (result.at("phase") != "finished" || result.at("tick") != finish || result.at("jumps") != 1 ||
        hits.size() != 1 || hits.at(0).at("samples") != 94 || hits.at(0).at("fell") != false ||
        result.at("score").at("total") != 3.49319768f)
        throw std::runtime_error("Village Ramp did not reproduce the original judged finish");

    return {{"passive_flight", passive_flight}, {"charged_jump", movement.at("longest_jump")},
            {"transfer_tick", transfer_tick}, {"longest_flight", movement.at("longest_flight")},
            {"judged_samples", hits.at(0).at("samples")}, {"score", result.at("score").at("total")},
            {"finish_tick", result.at("tick")}};
}
} // namespace boarder::schedules
