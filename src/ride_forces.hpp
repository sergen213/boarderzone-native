#pragma once
#include "board_config.hpp"
#include "movement.hpp"
#include "ride_surface.hpp"
#include <optional>

namespace boarder {
struct RiderConfig;
struct CantingDamping {
    CantingDamping(float start_speed, float end_speed, float end_factor);
    double operator()(float speed) const;

private:
    float slope_, offset_, minimum_, maximum_;
};

struct RideForceTuning {
    float mass, fluid_friction_coeff;
    float air_fluid_friction_coeff, air_fluid_friction_coeff_fall;
    float normal_friction_coeff, fall_friction_factor_norm, fall_friction_factor_fluid;
    float squat_fluid_friction_factor;
    float board_dir_scale, board_friction_scale, board_friction_coeff, board_canting_friction_coeff;
    float halfpipe_board_friction_coeff, halfpipe_board_canting_friction_coeff;
    CantingDamping damping;
};

// Processed controls, not keyboard samples. The two offsets gate state 6 only
// (controls +64/+68); their underlying pose calculation isn't part of this step.
struct GroundControls {
    bool falling, squatting;
    int state;
    float first_offset, second_offset;
    float steering, cant_angle; // controls +24/+28, radians for cant
    bool halfpipe;
    float standard_direction_scale; // physics +428, not the board scale
};
struct GroundForces {
    glm::vec3 resistance;
    std::optional<glm::vec3> direction; // Absence means no second force slot.
};

// Shared by directional resistance and post-contact body reconstruction.
double ride_inverse_root(float squared);
glm::vec3 travel_direction(glm::vec3 velocity);

// Shared by board marks, powder and landing audio. An absent observation
// differs from stationary travel, which has a defined alignment.
struct BoardSlipPlane {
    glm::vec3 travel{}, across{};
    glm::dvec3 projected{};
    float travel_squared = 0, across_squared = 0;
    double forward() const;
    double lateral() const;
};
std::optional<BoardSlipPlane> board_slip_plane(const HeightField* grid, glm::vec3 position,
                                              glm::vec3 velocity, const glm::vec3* board_axis);

RideBasis spin_ride_basis(glm::vec3 axis);
glm::vec3 spin_ride_vector(glm::vec3 axis, glm::vec3 vector);
bool allows_direction(const GroundControls& controls);

RideForceTuning read_ride_force_tuning(const RiderConfig& config);

// G 10098b58: airborne (+370) and ground are exclusive. Velocity (+208) can
// differ from momentum / mass; speed (+394) is cached before the force step.
glm::vec3 ride_air_resistance(const RideForceTuning& tuning, glm::vec3 velocity, bool falling);
GroundForces ride_ground_forces(const RideForceTuning& tuning, BoardFriction board, const RideFactors& surface,
                                const GroundControls& controls, const RideBasis& rotation, glm::vec3 velocity, float speed);

nlohmann::json inspect_ride_forces(const Installation& game, std::string_view player_config, double speed);
} // namespace boarder
