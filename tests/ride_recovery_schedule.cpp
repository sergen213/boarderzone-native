#include "ride_schedules.hpp"

#include <glm/geometric.hpp>
#include <stdexcept>
#include <utility>

namespace boarder::schedules {
namespace {
using nlohmann::json;

void require(bool condition, const char* message) {
    if (!condition) throw std::logic_error(message);
}

void check_warp_frame(const LiveFrame& before, const LiveFrame& after) {
    require(after.tick == before.tick + 1 && before.phase == RacePhase::running &&
            after.phase == before.phase && after.elapsed == before.elapsed + .01f &&
            after.results == before.results,
            "Return to track changed the running race clock or split results");
    require(after.previous_display_position == before.display_position() && !after.falling,
            "Return to track lost the previous display pose or retained the fall");
}

json truck_recovery(LiveRide& ride, bool manual) {
    // A neutral coast reaches the Village truck at movement step 303,
    // and the last fallen sample is movement step 654 (after countdown).
    constexpr unsigned impact = 604, recovered = 956;
    float approach_speed = 0, impact_speed = 0;
    LiveFrame before;
    json before_report, warp;
    const auto final = compare(manual ? "manual return while fallen" : "automatic truck recovery", ride, recovered + 12,
        [&](unsigned tick, const LiveRide&) {
            // Request the manual return on the same dispatch on which the
            // neutral run auto-recovers. Only one of the two may fire.
            return Command{.recover = manual && tick == recovered - 1};
        },
        [&](unsigned, const LiveRide& live) {
            const auto& frame = live.frame();
            if (frame.tick == impact - 1) {
                require(!frame.falling, "Rider was falling before the truck impact");
                approach_speed = frame.speed;
            } else if (frame.tick == impact) {
                require(approach_speed > 10 && frame.speed < 3 && frame.falling &&
                        live.collision_sound().file == "data/snd/gen_coll.au",
                        "Neutral coast did not produce the truck fall");
                impact_speed = frame.speed;
            } else if (frame.tick == recovered - 1) {
                require(frame.falling && live.recovery_count() == 0,
                        "Truck fall cleared before its recovery dispatch");
                before = frame;
                before_report = live.report();
            } else if (frame.tick == recovered) {
                check_warp_frame(before, frame);
                const auto after = live.report();
                const auto& previous = before_report.at("movement");
                const auto& movement = after.at("movement");
                const auto displacement = glm::length(frame.position - before.position);
                const auto travel = movement.at("distance_3d").get<double>() - previous.at("distance_3d").get<double>();
                require(displacement > 1 && travel > 0 && travel < displacement / 10,
                        "Recovery counted the warp as travel or omitted post-warp movement");
                require(after.at("gate_ticks") == before_report.at("gate_ticks") &&
                        after.at("score_centiseconds") == before_report.at("score_centiseconds"),
                        "Recovery changed the latched gates or score clock");
                require(!previous.at("longest_flight").is_null() &&
                        movement.at("complete_flights") == previous.at("complete_flights") &&
                        movement.at("longest_flight") == previous.at("longest_flight") &&
                        movement.at("peak_speed") == previous.at("peak_speed") &&
                        movement.at("speed_thresholds") == previous.at("speed_thresholds"),
                        "Recovery lost or invented a completed movement measurement");
                warp = {{"tick", frame.tick}, {"displacement", displacement}, {"travel", travel},
                        {"elapsed", frame.elapsed}, {"completed_flights", movement.at("complete_flights")}};
            }
        });
    require(!warp.is_null() && final.at("falls") == 1 && final.at("manual_recoveries") == unsigned(manual) &&
            final.at("auto_recoveries") == unsigned(!manual) && final.at("movement").at("first_braking_stop").is_null(),
            "Neutral crash did not recover once by the requested path");
    return {{"fall_tick", impact}, {"approach_speed", approach_speed}, {"impact_speed", impact_speed},
            {"warp", std::move(warp)}};
}

json return_with_pending_charge(LiveRide& ride) {
    constexpr unsigned release = 501, end = 530;
    LiveFrame pending;
    unsigned return_tick = 0;
    const auto final = compare("return with queued jump", ride, end,
        [&](unsigned tick, const LiveRide&) {
            return Command{.actions = {.forward = tick >= 341 && tick < 441, .jump = tick >= 441 && tick < release},
                           .recover = pending.tick != 0 && tick == pending.tick};
        },
        [&](unsigned dispatch, const LiveRide& live) {
            const auto& frame = live.frame();
            if (pending.tick && dispatch == pending.tick) {
                check_warp_frame(pending, frame);
                require(frame.jump_load == 0 && frame.spin_load == 0 && frame.flip_load == 0,
                        "Manual return retained the jump charge");
                return_tick = frame.tick;
            } else if (!pending.tick && dispatch >= release && frame.control_state == 5) {
                // State 5 is a charged release. Zero transfers here proves
                // the impulse is queued, not a jump that already happened.
                require(frame.jump_load > 0 && live.report().at("jumps") == 0,
                        "The charge witness did not queue an untransferred jump");
                pending = frame;
            }
        });
    require(return_tick && end - return_tick >= 12 && final.at("manual_recoveries") == 1 &&
            final.at("auto_recoveries") == 0 && final.at("jumps") == 0 &&
            final.at("movement").at("longest_jump").is_null(),
            "Queued jump transferred after manual return or the charge witness was incomplete");
    return {{"queued_tick", pending.tick}, {"load_before_return", pending.jump_load}, {"return_tick", return_tick},
            {"jump_transfers", final.at("jumps")}};
}
} // namespace

nlohmann::json recovery(const Installation& game) {
    LiveRide ride(game, easy, akiko, board, "night");
    return {{"automatic", truck_recovery(ride, false)}, {"manual", truck_recovery(ride, true)},
            {"cancelled_charge", return_with_pending_charge(ride)}};
}
} // namespace boarder::schedules
