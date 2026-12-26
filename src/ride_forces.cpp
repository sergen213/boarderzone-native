#include "ride_forces.hpp"
#include "rider_config.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace boarder {
namespace {
constexpr std::string_view general_config = "Data/Characters/plrgencnf.txt";

// HMG_HTL_2 10001590. Generate the seed coefficients analytically rather
// than embedding the DLL's table. On each mantissa interval [a,b], the
// line q*(p-x/2) has equal relative error at a and b, and the opposite
// error at 2p/3. The second exponent parity scales the slope by 1/sqrt(8).
struct RootSeed {
    std::uint32_t intercept;
    float scale;
};

std::array<RootSeed, 64> root_seeds() {
    std::array<RootSeed, 64> seeds;
    for (unsigned i = 0; i < 32; ++i) {
        const double a = 1 + i / 32.0, b = a + 1 / 32.0;
        const double p = (a + b + std::sqrt(a * b)) / 2;
        const double peak = 2 * p / 3;
        const double q = 2 / (peak * std::sqrt(peak) + (p - a / 2) * std::sqrt(a));
        const auto truncated = std::uint32_t(p * (1 << 21)) << 2;
        seeds[i] = {0x5f000000u + truncated, float(q / std::sqrt(8.0))};
        seeds[i + 32] = {0x5e400000u + truncated, float(q)};
    }
    return seeds;
}

} // namespace

double ride_inverse_root(float squared) {
    static const auto seeds = root_seeds();
    const auto bits = std::bit_cast<std::uint32_t>(squared);
    const auto seed = seeds[(bits >> 18) & 63];
    const auto half = bits - 0x800000u;
    const double estimate = double(seed.scale) * std::bit_cast<float>(seed.intercept - (half >> 1));
    return (1.5 - double(std::bit_cast<float>(half)) * estimate * estimate) * estimate;
}

namespace {
glm::vec3 scaled(glm::vec3 vector, double factor) {
    return {float(vector.x * factor), float(vector.y * factor), float(vector.z * factor)};
}

} // namespace

glm::vec3 travel_direction(glm::vec3 velocity) {
    // G 10098d5c: compare before spilling y² and z² to floats. The root
    // argument, unlike the comparison, uses the two rounded squares.
    const double x = double(velocity.x) * velocity.x;
    const double y = double(velocity.y) * velocity.y;
    const double z = double(velocity.z) * velocity.z;
    if (x + z + y <= std::numeric_limits<float>::epsilon()) return glm::vec3(0);
    return scaled(velocity, ride_inverse_root(float(x + (double(float(z)) + float(y)))));
}

// HTL 10005e90 builds a basis from the spin axis and the cyclic component
// differences. Keeping its float stores matters: even an algebraically
// equivalent Rodrigues rotation changes the lateral velocity projection.
RideBasis spin_ride_basis(glm::vec3 axis) {
    const float squared = float(double(axis.x) * axis.x + double(axis.y) * axis.y + double(axis.z) * axis.z);
    if (squared == 0) return {1,0,0, 0,1,0, 0,0,1};

    const double reciprocal = ride_inverse_root(squared);
    const auto unit = scaled(axis, reciprocal);
    const float angle = float(squared * reciprocal);
    const double middle = axis.z * reciprocal - unit.x;
    const glm::vec3 differences(unit.y - unit.z, float(middle), unit.x - unit.y);
    const float length_squared = float(double(differences.z) * differences.z + middle * middle +
                                       differences.x * differences.x);
    const auto tangent = scaled(differences, ride_inverse_root(length_squared));
    const glm::vec3 perpendicular(glm::cross(glm::dvec3(unit), glm::dvec3(tangent)));
    const float sine = float(std::sin(double(angle))), cosine = float(std::cos(double(angle)));
    RideBasis result;
    for (int row = 0; row < 3; ++row) {
        const float along = float(double(tangent[row]) * cosine + double(perpendicular[row]) * sine);
        const float across = float(double(perpendicular[row]) * cosine - double(tangent[row]) * sine);
        // HTL 10006aee and 100058f0 have different sum orders per entry.
        for (int column = 0; column < 3; ++column) {
            const double fixed = double(unit[row]) * unit[column];
            const double first = double(along) * tangent[column];
            const double second = double(across) * perpendicular[column];
            result[row * 3 + column] = float(row == 1 && column != 0 ? first + fixed + second :
                                              std::abs(row - column) == 2 ? first + second + fixed :
                                              fixed + second + first);
        }
    }
    return result;
}

glm::vec3 spin_ride_vector(glm::vec3 axis, glm::vec3 vector) {
    const auto spin = spin_ride_basis(axis);
    glm::vec3 result;
    for (int row = 0; row < 3; ++row) {
        const double x = double(spin[3 * row]) * vector.x;
        const double y = double(spin[3 * row + 1]) * vector.y;
        const double z = double(spin[3 * row + 2]) * vector.z;
        result[row] = float(row == 0 ? z + y + x : z + x + y);
    }
    return result;
}

bool allows_direction(const GroundControls& controls) {
    // G 10096ca0: the equality case still permits a second force.
    return !controls.falling && (controls.state != 6 ||
        (std::abs(controls.first_offset) <= 0.05f && std::abs(controls.second_offset) <= 0.05f));
}

CantingDamping::CantingDamping(float start_speed, float end_speed, float end_factor)
    : minimum_(std::min(1.f, end_factor)), maximum_(std::max(1.f, end_factor)) {
    // G 1009772d and 100d2f00: the offset uses the unrounded slope.
    if (start_speed == end_speed) throw std::runtime_error("Canting damping speeds must differ");
    const double slope = (double(end_factor) - 1) / (double(end_speed) - start_speed);
    slope_ = float(slope);
    offset_ = float(1 - slope * start_speed);
}

double CantingDamping::operator()(float speed) const {
    return std::clamp<double>(double(speed) * slope_ + offset_, minimum_, maximum_);
}

RideForceTuning read_ride_force_tuning(const RiderConfig& config) {
    const auto& general = config.general;
    return {config.mass, number(config.player, "fluid_friction_coeff", 3),
            number(general, "air_fluid_friction_coeff", 4), number(general, "air_fluid_friction_coeff_fall", 12),
            number(general, "normal_friction_coeff", .1f), number(general, "fall_friction_factor_norm", 6),
            number(general, "fall_friction_factor_fluid", 10), number(general, "squat_fluid_friction_factor", .5f),
            number(general, "board_dir_scale", .7f), number(general, "board_friction_scale", 200),
            number(general, "board_friction_coeff", .5f), number(general, "board_canting_friction_coeff", .5f),
            number(general, "halfpipe_board_friction_coeff", 1), number(general, "halfpipe_board_canting_friction_coeff", .75f),
            {number(general, "canting_damping_start_speed", 17), number(general, "canting_damping_end_speed", 35),
             number(general, "max_canting_damping", .15f)}};
}

glm::vec3 ride_air_resistance(const RideForceTuning& tuning, glm::vec3 velocity, bool falling) {
    return -velocity * (falling ? tuning.air_fluid_friction_coeff_fall : tuning.air_fluid_friction_coeff);
}

GroundForces ride_ground_forces(const RideForceTuning& tuning, BoardFriction board, const RideFactors& surface,
                                const GroundControls& controls, const RideBasis& rotation, glm::vec3 velocity, float speed) {
    // G 10098c91..10098eca: falling replaces both material factors. Squat
    // still multiplies the fluid term, not the load-dependent friction.
    const float friction = controls.falling ? tuning.fall_friction_factor_norm : float(surface.friction_factor);
    const float normal = float(double(board.normal_scale) * tuning.normal_friction_coeff * friction);
    const float load = float(double(normal) * tuning.mass * gravity_force(1.f).y);
    float fluid = tuning.fluid_friction_coeff *
                  (controls.falling ? tuning.fall_friction_factor_fluid : float(surface.fluid_friction_factor));
    if (controls.squatting) fluid *= tuning.squat_fluid_friction_factor;
    const auto direction = travel_direction(velocity);
    GroundForces result;
    for (int i = 0; i < 3; ++i)
        result.resistance[i] = float(-double(velocity[i]) * fluid - double(direction[i]) * load);
    if (!allows_direction(controls)) return result;

    // G 10098f28..10099112: turn the first column around the second, then
    // project the original velocity onto that axis. No time step here.
    const auto spin = glm::vec3(rotation[1], rotation[4], rotation[7]) * (tuning.board_dir_scale * controls.steering);
    const auto axis = spin_ride_vector(spin, {rotation[0], rotation[3], rotation[6]});
    const float projection = float(double(axis.x) * velocity.x +
                                   (double(axis.z) * velocity.z + double(axis.y) * velocity.y));
    const float scale = float(tuning.damping(speed) * tuning.mass * tuning.board_friction_scale);
    const double cant = std::sin(std::abs(double(controls.cant_angle)));
    const double grip = controls.halfpipe
        ? tuning.halfpipe_board_friction_coeff + tuning.halfpipe_board_canting_friction_coeff * cant
        : (tuning.board_friction_coeff + tuning.board_canting_friction_coeff * cant) * controls.standard_direction_scale;
    // Unlike normal and fluid drag, 10098f2f stores without popping:
    // multiply the register value by the board factor before rounding.
    const float surface_scale = float(board.direction_scale * surface.direction_friction_factor);
    result.direction = scaled(axis, -grip * scale * projection * surface_scale);
    return result;
}

nlohmann::json inspect_ride_forces(const Installation& game, std::string_view player_config, double speed) {
    using nlohmann::json;
    if (!std::isfinite(speed) || speed < 0 || speed > std::numeric_limits<float>::max())
        throw std::runtime_error("Ride speed must be a finite nonnegative float");
    const auto tuning = read_ride_force_tuning({game, player_config});
    const glm::vec3 velocity(float(speed), 0, 0);
    const auto ground = [&](GroundControls controls) {
        return ride_ground_forces(tuning, {1, 1}, {1, 1, 1, 0}, controls,
                                  {1, 0, 0, 0, 1, 0, 0, 0, 1}, velocity, velocity.x);
    };
    GroundControls controls{false, false, 1, 0, 0, 0, 0, false, 1};
    const auto upright = ground(controls);
    controls.squatting = true;
    const auto squat = ground(controls);
    controls.squatting = false;
    controls.falling = true;
    const auto fallen = ground(controls);
    controls.falling = false;
    controls.halfpipe = true;
    const auto halfpipe = ground(controls);
    const auto force = [](float value) {
        if (!std::isfinite(value)) throw std::runtime_error("Ride force exceeds float range");
        return value;
    };
    return {{"player_config", player_config}, {"general_config", general_config}, {"speed", velocity.x},
            {"conditions", "Signed X forces for +X lateral motion, identity board basis, zero steering and cant, "
                           "unit board, surface and rider scales. Separate branches, not a contact or trajectory prediction."},
            {"mass", tuning.mass}, {"fluid_friction_coeff", tuning.fluid_friction_coeff},
            {"canting_damping", tuning.damping(velocity.x)},
            {"air", {{"resistance_x", force(ride_air_resistance(tuning, velocity, false).x)},
                     {"fall_resistance_x", force(ride_air_resistance(tuning, velocity, true).x)}}},
            {"ground", {{"resistance_x", force(upright.resistance.x)},
                        {"squat_resistance_x", force(squat.resistance.x)},
                        {"fall_resistance_x", force(fallen.resistance.x)},
                        {"direction_x", force(upright.direction->x)},
                        {"halfpipe_direction_x", force(halfpipe.direction->x)}}}};
}
} // namespace boarder
