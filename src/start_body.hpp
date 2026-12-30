#pragma once
#include "movement.hpp"
#include "installation.hpp"
#include <cstddef>
#include <nlohmann/json_fwd.hpp>
#include <vector>

namespace boarder {
struct RiderConfig;
struct RideReset {
    glm::vec3 position;
    RideBasis rotation;
};
struct RideStart {
    RideBody body;
    RideVelocity velocity;
    RideBasis inertia;
    float mass, speed;
    bool no_contact;
    RideReset reset; // Initial +3b4/+3cc and +3c0/+3f0, not a permanent checkpoint.
};
struct RideSpawn {
    glm::vec3 position, direction;
};
struct RideStartTuning {
    float mass, speed, height;
};

// G 10097b70. Positive Y points down. The input Y position is replaced.
RideBasis start_rotation(glm::vec3 surface_normal, glm::vec3 direction);
RideStart start_body(const HeightField& terrain, RideSpawn spawn, RideStartTuning tuning, bool goofy = false);
// G 10085254: reset from the saved transform when there is no active override.
RideStart reset_body(const HeightField& terrain, const RideReset& reset, RideStartTuning tuning);

// First listed Player_Start_Location, ordinary forward start. No grid assignment.
RideSpawn read_solo_spawn(const Installation& game, std::string_view course);
// Championship downhill practice uses a one-rider race grid.
RideSpawn read_practice_spawn(const Installation& game, std::string_view course);
enum class RaceGrid { SoloWithOpponents, Network };
std::vector<RideSpawn> read_race_spawns(const Installation& game, std::string_view course,
                                        std::size_t count, RaceGrid grid = RaceGrid::SoloWithOpponents);
RideStartTuning read_start_tuning(const RiderConfig& config);
RideStart read_start_body(const Installation& game, std::string_view course,
                          std::string_view player, std::string_view board);
nlohmann::json inspect_start_body(const Installation& game, std::string_view course,
                                  std::string_view player, std::string_view board);
} // namespace boarder
