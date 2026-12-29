#include "impact_probe.hpp"
#include "installation.hpp"
#include "live_ride.hpp"
#include "placement_mask.hpp"
#include "ride_surface.hpp"
#include "scenery_detail.hpp"

#include <algorithm>
#include <array>
#include <glm/geometric.hpp>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace boarder {
namespace {
using nlohmann::json;
constexpr auto course = "data/levels/village/tracks/easy/resource_config.txt";
constexpr auto placements = "data/levels/village/tracks/easy/object_data.txt";
constexpr auto level_data = "data/levels/village/tracks/easy/night/level_data.txt";
constexpr auto player = "data/characters/akiko/plrcnf.txt";
constexpr auto board = "data/boards/board_1/boardcnf.txt";
constexpr auto weather = "night";

struct TruckPlacement {
    std::size_t record;
    glm::vec3 location, offset;
};

std::vector<TruckPlacement> truck_placements(const Installation& game, PlacementMask mask) {
    std::vector<TruckPlacement> trucks;
    const auto shift = object_location_offset(game);
    std::size_t record = 0;
    for (auto& placement : read_settings(game.require(placements))) {
        ++record;
        for (auto& letter : placement.name)
            if (letter >= 'A' && letter <= 'Z') letter += 'a' - 'A';
        if (!mask.includes(placement.name, placement.children) || placement.name != "truck") continue;
        trucks.push_back({record, vector3(placement.children, "loc") + shift,
                          vector3(placement.children, "offset", glm::vec3(0))});
    }
    return trucks;
}

json blocked(std::string_view reason, std::string_view missing) {
    return {{"status", "BLOCKED"}, {"reason", reason}, {"missing", json::array({missing})}};
}

[[noreturn]] void failed(std::string_view reason) {
    throw std::runtime_error("Village Easy/night Akiko Board 1 neutral coast: " + std::string(reason) +
                             "; this scenario assumes the original course and handling (mods can change the route)");
}

std::array<float, 3> xyz(glm::vec3 value) { return {value.x, value.y, value.z}; }

json coast_and_recover(const Installation& game, std::vector<TruckPlacement>& trucks, std::string_view clip) {
    LiveRide ride(game, course, player, board, weather);
    if (ride.report().at("safety_paths") == 0)
        return blocked("The Village Easy scenario needs an authored recovery path", "Village Easy safety spline");

    // The sweep publishes its winning placement's emitter, not the contact
    // point. Match that origin to the installed Truck records, not to a fixed
    // coordinate or the shared collision clip alone.
    for (auto& truck : trucks) {
        truck.location.y = float(ride_surface_height(ride.terrain(), truck.location.x, truck.location.z));
        truck.location += truck.offset;
    }

    // The stock coast hits at completed tick 604 and auto-recovers at 956.
    // Discover both events in bounded play rather than assuming those ticks.
    constexpr unsigned approach_limit = 900, recovery_limit = 600, resumed_ticks = 12;
    while (ride.frame().tick < approach_limit && !ride.frame().terminal()) {
        const auto before = ride.frame();
        ride.step({});
        const auto hit = ride.frame();
        const auto emitter = ride.collision_sound();
        if (emitter.file != clip) continue;
        const auto truck = std::ranges::find(trucks, emitter.position, &TruckPlacement::location);
        if (truck == trucks.end()) continue;

        const auto hit_report = ride.report();
        const auto delta = hit.velocity - before.velocity;
        const float incoming = glm::length(before.velocity);
        const float deceleration = -glm::dot(delta, before.velocity);
        if (hit_report.at("sweeps") == 0 || before.phase != RacePhase::running || before.falling || !hit.falling ||
            !(incoming > 0 && hit.speed < .5f * before.speed && deceleration > .5f * before.speed * incoming))
            failed("a truck sweep did not knock down and sharply decelerate the moving rider on the contact tick");

        const auto recoveries = ride.recovery_count();
        while (ride.frame().tick < hit.tick + recovery_limit && !ride.frame().terminal()) {
            const auto fallen = ride.frame();
            ride.step({});
            if (ride.recovery_count() == recoveries) continue;
            const auto recovered = ride.frame();
            const auto recovery_report = ride.report();
            const float displacement = glm::length(recovered.position - fallen.position);
            if (ride.recovery_count() != recoveries + 1 || recovery_report.at("manual_recoveries") != 0 ||
                !fallen.falling || recovered.falling || recovered.phase != RacePhase::running ||
                !(recovered.elapsed == fallen.elapsed + .01f && recovered.speed > 0 && displacement > 0))
                failed("the crash did not lead to an automatic return to a live, moving rider on the running clock");

            for (unsigned i = 0; i < resumed_ticks; ++i) {
                ride.step({});
                if (ride.frame().falling || ride.frame().phase != RacePhase::running ||
                    ride.recovery_count() != recoveries + 1)
                    failed("the rider did not keep riding after automatic recovery");
            }
            const float resumed_distance = glm::length(ride.frame().position - recovered.position);
            if (!(resumed_distance > 0 && ride.frame().elapsed > recovered.elapsed))
                failed("the recovered rider or clock stopped advancing");

            return {{"status", "PASS"}, {"course", course}, {"weather", weather}, {"rider", player}, {"board", board},
                    {"controls", "neutral"}, {"obstacle", "Truck"}, {"placement_record", truck->record},
                    {"collision_source", emitter.source}, {"emitter_origin_m", xyz(emitter.position)},
                    {"impact_tick", hit.tick}, {"sweeps_at_impact", hit_report.at("sweeps")},
                    {"approach_speed_mps", before.speed}, {"impact_speed_mps", hit.speed},
                    {"approach_velocity_mps", xyz(before.velocity)}, {"impact_velocity_mps", xyz(hit.velocity)},
                    {"velocity_change_mps", xyz(delta)}, {"opposing_velocity_change_mps", deceleration / incoming},
                    {"recovery_tick", recovered.tick}, {"fallen_ticks_until_recovery", recovered.tick - hit.tick},
                    {"automatic_recoveries", recovery_report.at("auto_recoveries")},
                    {"recovery_displacement_m", displacement}, {"recovery_speed_mps", recovered.speed},
                    {"running_clock_before_recovery_s", fallen.elapsed}, {"running_clock_after_recovery_s", recovered.elapsed},
                    {"resumed_ticks", resumed_ticks}, {"resumed_displacement_m", resumed_distance}};
        }
        failed("the rider did not automatically recover within six seconds of the truck collision");
    }
    failed("the rider did not hit an authored Truck before tick 900");
}
} // namespace

nlohmann::json check_impact(const Installation& game) {
    try {
        const auto shared = read_settings(game.require("data/general/object_classes.txt"));
        const auto night = read_settings(game.require("data/general/night/object_classes.txt"));
        const auto level = read_settings(game.require(level_data));
        if (halfpipe_level(level))
            return blocked("This Village Easy layout uses halfpipe movement", "Village Easy downhill layout");
        PlacementMask mask;
        mask.configure(shared);
        mask.configure(night);
        mask.configure(level);
        auto trucks = truck_placements(game, mask);
        if (trucks.empty())
            return blocked("The Village Easy night layout has no active Truck placement", "active Truck placement");
        const auto* truck = find_setting(night, "Truck_Class");
        if (!truck) truck = find_setting(shared, "Truck_Class");
        const auto clip = truck ? text(truck->children, "collision_sound_file", "") : "";
        if (clip.empty())
            return blocked("A Truck collision emitter is needed to identify the winning sweep", "Truck collision emitter");
        return coast_and_recover(game, trucks, clip);
    } catch (const std::runtime_error& error) {
        constexpr std::string_view missing = "Missing game file: ";
        const std::string_view message = error.what();
        if (message.starts_with(missing))
            return blocked("Installed Village Easy impact assets are incomplete", message.substr(missing.size()));
        throw;
    }
}
} // namespace boarder
