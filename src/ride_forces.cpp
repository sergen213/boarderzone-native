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

namespace {
double slip_dot(glm::dvec3 a, glm::dvec3 b) {
    return a.z * b.z + a.y * b.y + a.x * b.x;
}

double alignment(glm::dvec3 projected, glm::vec3 axis, float squared) {
    const float length_squared = float(slip_dot(projected, projected));
    // The unordered branch of the second clamp selects -1 for 0/0.
    if (length_squared == 0) return -1;
    const double lengths = std::sqrt(double(length_squared)) * std::sqrt(double(squared));
    return std::clamp(slip_dot(projected, axis) / lengths, -1., 1.);
}
} // namespace

std::optional<BoardSlipPlane> board_slip_plane(const HeightField* grid, glm::vec3 position,
                                              glm::vec3 velocity, const glm::vec3* board_axis) {
    // G 1008ed64 and 1008efd4 store Y² and Z² before the strict test,
    // unlike the travel direction used by resistance.
    constexpr auto epsilon = std::numeric_limits<float>::epsilon();
    const double x = double(velocity.x) * velocity.x;
    const float y = velocity.y * velocity.y, z = velocity.z * velocity.z;
    if (x + y + z < epsilon) return BoardSlipPlane{};
    if (!grid) return std::nullopt;
    const auto travel = scaled(velocity, ride_inverse_root(float(double(z) + y + x)));
    const auto normal = ride_surface_normal(*grid, position.x, position.z);
    const glm::vec3 across(glm::cross(glm::dvec3(normal), glm::dvec3(travel)));
    const double transverse = slip_dot(across, across);
    if (transverse < epsilon) return BoardSlipPlane{};
    if (!board_axis) return std::nullopt;

    // The travel denominator stays live, the transverse one is reloaded.
    // Only X survives both scaled projections without a float store.
    const auto project = [&](glm::vec3 axis, double squared) {
        const double scale = slip_dot(*board_axis, axis) / squared;
        return glm::dvec3(axis.x * scale, float(axis.y * scale), float(axis.z * scale));
    };
    const double along = slip_dot(travel, travel);
    return BoardSlipPlane{travel, across, project(travel, along) + project(across, float(transverse)),
                          float(along), float(transverse)};
}

double BoardSlipPlane::forward() const {
    // G 1008f168..1008f1ec rounds the projected vector; 1008eefc does not.
    return travel_squared == 0 ? 1 : alignment(glm::vec3(projected), travel, travel_squared);
}

double BoardSlipPlane::lateral() const {
    return across_squared == 0 ? 0 : alignment(projected, across, across_squared);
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
    return ride_world_vector(spin_ride_basis(axis), vector);
}

bool allows_direction(const GroundControls& controls) {
    // G 10096ca0: the equality case still permits a second force.
    return !controls.falling && (controls.state != 6 ||
        (std::abs(controls.first_offset) <= 0.05f && std::abs(controls.second_offset) <= 0.05f));
}

CantingDamping::CantingDamping(float start_speed, float end_speed, float end_factor)
    : minimum_(std::min(1.f, end_factor)), maximum_(std::max(1.f, end_factor)) {
    // G 1009772d and 100d2f00: the offset uses the unrounded slope.
    // Coincident speeds give an infinite slope under masked x87 division.
    // With identical output bounds the slope is immaterial.
    const double slope = start_speed != end_speed ? (double(end_factor) - 1) / (double(end_speed) - start_speed)
                         : end_factor == 1 ? 0 : std::copysign(std::numeric_limits<double>::infinity(), end_factor - 1);
    slope_ = float(slope);
    offset_ = float(1 - slope * start_speed);
}

double CantingDamping::operator()(float speed) const {
    // G 1009bc49..62 and 10099146..72: unordered skips the upper
    // clamp but selects the lower bound for both grip and yaw.
    const double value = double(speed) * slope_ + offset_;
    if (value > maximum_) return maximum_;
    return value >= minimum_ ? value : minimum_;
}

RideForceTuning read_ride_force_tuning(const RiderConfig& config) {
    const auto& general = config.general;
    return {config.mass, rider_number(config.player, "fluid_friction_coeff", 3),
            rider_number(general, "air_fluid_friction_coeff", 4),
            rider_number(general, "air_fluid_friction_coeff_fall", 12),
            rider_number(general, "normal_friction_coeff", .1f),
            rider_number(general, "fall_friction_factor_norm", 6),
            rider_number(general, "fall_friction_factor_fluid", 10),
            rider_number(general, "squat_fluid_friction_factor", .5f),
            rider_number(general, "board_dir_scale", .7f),
            rider_number(general, "board_friction_scale", 200),
            rider_number(general, "board_friction_coeff", .5f),
            rider_number(general, "board_canting_friction_coeff", .5f),
            rider_number(general, "halfpipe_board_friction_coeff", 1),
            rider_number(general, "halfpipe_board_canting_friction_coeff", .75f),
            {rider_number(general, "canting_damping_start_speed", 17),
             rider_number(general, "canting_damping_end_speed", 35),
             rider_number(general, "max_canting_damping", .15f)}};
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
