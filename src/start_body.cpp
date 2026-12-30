#include "start_body.hpp"
#include "board_config.hpp"
#include "ride_forces.hpp"
#include "rider_config.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <nlohmann/json.hpp>
#include <span>
#include <stdexcept>

namespace boarder {
namespace {
glm::vec3 scale(glm::vec3 v, double factor) {
    return {float(v.x * factor), float(v.y * factor), float(v.z * factor)};
}

glm::vec3 unit(glm::vec3 v, bool projected) {
    const double x = double(v.x) * v.x, y = double(v.y) * v.y, z = double(v.z) * v.z;
    // G 10097bad normalizes the supplied direction regardless of scale.
    // Only the two projected axes have an epsilon gate (10097d51, 10097e2f).
    const float squared = float((z + y) + x);
    if (!(squared > 0) || (projected && (x + z) + y <= std::numeric_limits<float>::epsilon()))
        throw std::runtime_error("Degenerate rider start direction");
    return scale(v, ride_inverse_root(squared));
}

glm::vec3 cross_product(glm::vec3 a, glm::vec3 b) {
    return glm::vec3(glm::cross(glm::dvec3(a), glm::dvec3(b)));
}

RideBasis diagonal(float x, float y, float z) {
    return {x, 0, 0, 0, y, 0, 0, 0, z};
}

// G 10097fd9: fixed diagonal multipliers, including the original float rounding.
RideBasis inertia_tensor(float mass) {
    const float scale = mass * (1.f / 12);
    return diagonal(3.6125002f * scale, 1.145f * scale, 3.3125002f * scale);
}

// HTL 100072a0 specialized to a diagonal tensor. Only the first cofactor
// and the first product retain full precision across the determinant spill.
RideBasis inverse_tensor(const RideBasis& inertia) {
    const float x = inertia[0], y = inertia[4], z = inertia[8];
    const double yz = double(y) * z;
    const double reciprocal = 1 / (yz * x);
    return diagonal(float(yz * reciprocal), (x * z) * float(reciprocal), (x * y) * float(reciprocal));
}
} // namespace

RideBasis start_rotation(glm::vec3 surface_normal, glm::vec3 direction) {
    // G 10097d4f–10097f30: project onto the slope, then remove roll.
    const auto down = -surface_normal;
    const auto tangent = unit(cross_product(down, unit(direction, false)), true);
    const auto forward = cross_product(tangent, down);
    const auto right = unit(cross_product({0, 1, 0}, forward), true);
    const auto vertical = unit(cross_product(forward, right), false);
    return {right.x, vertical.x, forward.x, right.y, vertical.y, forward.y, right.z, vertical.z, forward.z};
}

RideStart start_body(const HeightField& terrain, RideSpawn spawn, RideStartTuning tuning, bool goofy) {
    // G 100844ba..1008452b mirrors both heading and signed speed.
    // Momentum still points downhill when the other foot leads.
    if (goofy) {
        spawn.direction = -spawn.direction;
        tuning.speed = -tuning.speed;
    }
    if (!(tuning.mass > 0) || !std::isfinite(tuning.mass)) throw std::runtime_error("Invalid rider mass");
    auto position = spawn.position;
    const auto rotation = start_rotation(ride_surface_normal(terrain, position.x, position.z), spawn.direction);
    position.y = float(ride_surface_height(terrain, position.x, position.z) - tuning.height);
    const auto inertia = inertia_tensor(tuning.mass);
    const glm::vec3 forward(rotation[2], rotation[5], rotation[8]);
    const auto momentum = scale(forward, double(tuning.mass) * tuning.speed);
    // G 100155d7 recomputes velocity from the stored momentum, not speed.
    const RideVelocity velocity{scale(momentum, 1.0 / tuning.mass), {}};
    const RideBody body{position, momentum, {}, rotation, inverse_tensor(inertia), 1.f / tuning.mass};
    return {body, velocity, inertia, tuning.mass, tuning.speed, true, {position, rotation}};
}

RideStart reset_body(const HeightField& terrain, const RideReset& reset, RideStartTuning tuning) {
    const auto& r = reset.rotation;
    return start_body(terrain, {reset.position, {r[2], r[5], r[8]}}, tuning);
}

namespace {
Settings start_objects(const Installation& game, std::string_view course) {
    const auto file = course_content_directory(resource_key(course)) + "object_data.txt";
    return read_settings(game.require(file));
}

RideSpawn marker_spawn(const Settings& fields) {
    // G 1004cdb0 → 100d3890 stores the unnormalized placement matrix.
    // Its third column is forward. start_body replaces Y with terrain clearance.
    const auto position = vector3(fields, "loc") + vector3(fields, "offset", glm::vec3(0));
    return {position, placement_basis(fields)[2]};
}
} // namespace

RideSpawn read_solo_spawn(const Installation& game, std::string_view course) {
    // G 10094497 reads the first marker directly.
    return marker_spawn(block(start_objects(game, course), "Player_Start_Location"));
}

namespace {
void read_grid(const Installation& game, std::string_view course, std::span<RideSpawn> grid, RaceGrid mode) {
    const bool network = mode == RaceGrid::Network;

    // G 100db510 dispatches each record at 100d8e1f; 1004cdb0 appends
    // before the list sentinel. Mode 6 (1014192b → 1007a0c0) advances
    // from the first marker BEFORE each placement (1007a52b, 1007a704).
    const auto objects = start_objects(game, course);
    const Settings* first = nullptr;
    std::size_t placed = 0;
    const auto matches = [](char c, char lower) {
        return c == lower || (c >= 'A' && c <= 'Z' && c + 'a' - 'A' == lower);
    };
    for (const auto& object : objects) {
        if (!std::ranges::equal(object.name, std::string_view("player_start_location"), matches)) continue;
        if (!first) {
            first = &object.children;
            // Mode 8 (G 10121f07) starts with the first marker, not the second.
            if (!network) continue;
        }
        grid[placed++] = marker_spawn(object.children);
        if (placed == grid.size()) return;
    }
    if (!first) throw std::runtime_error("Missing Player_Start_Location for race grid");
    if (!network) grid[placed++] = marker_spawn(*first);
    for (std::size_t i = 0; placed < grid.size(); ++i) grid[placed++] = grid[i];
}
} // namespace

RideSpawn read_practice_spawn(const Installation& game, std::string_view course) {
    // G 10077478 advances before placement; 10077485 wraps past the sentinel.
    RideSpawn spawn;
    read_grid(game, course, {&spawn, 1}, RaceGrid::SoloWithOpponents);
    return spawn;
}

std::vector<RideSpawn> read_race_spawns(const Installation& game, std::string_view course,
                                        std::size_t count, RaceGrid mode) {
    if (count == 0 || count > (mode == RaceGrid::Network ? 8u : 6u))
        throw std::runtime_error("Invalid number of riders for this grid");
    std::vector<RideSpawn> grid(count);
    read_grid(game, course, grid, mode);
    return grid;
}

RideStartTuning read_start_tuning(const RiderConfig& config) {
    return {config.mass, rider_number(config.general, "player_init_speed", 3.5f),
            rider_number(config.general, "start_height", 1.65f)};
}

RideStart read_start_body(const Installation& game, std::string_view course,
                          std::string_view player, std::string_view board) {
    // Board coefficients affect subsequent compensation and drag, not the tensor or spawn velocity.
    game.require(board);
    return start_body(read_terrain(game, course), read_solo_spawn(game, course), read_start_tuning({game, player}));
}

nlohmann::json inspect_start_body(const Installation& game, std::string_view course,
                                  std::string_view player, std::string_view board) {
    const auto spawn = read_solo_spawn(game, course);
    const auto tuning = read_start_tuning({game, player});
    const auto friction = BoardConfig(game, board).friction;
    const auto start = start_body(read_terrain(game, course), spawn, tuning);
    const auto& body = start.body;
    const auto xyz = [](glm::vec3 v) { return std::array{v.x, v.y, v.z}; };
    return {{"course", course}, {"player", player}, {"board", board},
            {"mode", "assumed solo forward downhill, before speed compensation"},
            {"placement", "first Player_Start_Location in file order (solo, no grid advance)"},
            {"direction", xyz(spawn.direction)}, {"height", tuning.height}, {"speed", start.speed},
            {"mass", start.mass}, {"inverse_mass", body.inverse_mass},
            {"inertia", start.inertia}, {"inverse_inertia", body.inverse_inertia},
            {"position", xyz(body.position)}, {"rotation", body.rotation},
            {"momentum", xyz(body.momentum)}, {"angular_momentum", xyz(body.angular_momentum)},
            {"velocity", xyz(start.velocity.linear)}, {"angular_velocity", xyz(start.velocity.angular)},
            {"no_contact", start.no_contact}, {"board_friction", {friction.normal_scale, friction.direction_scale}},
            {"reset", {{"position", xyz(start.reset.position)}, {"rotation", start.reset.rotation}}}};
}
} // namespace boarder
