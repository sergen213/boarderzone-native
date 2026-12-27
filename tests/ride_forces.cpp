#include "ride_forces.hpp"
#include "ride_impulse.hpp"
#include "rider_config.hpp"
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <limits>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace {
using namespace boarder;
void check(bool ok, const char* message) { if (!ok) throw std::logic_error(message); }

const RideForceTuning tuning{10, 2, 7, 11, 0.125f, 4, 5, 0.25f, 1, 0.5f, 2, 4, 1, 2, {2, 10, 0.5f}};
constexpr RideBasis identity{1, 0, 0, 0, 1, 0, 0, 0, 1};
constexpr BoardFriction board{0.5f, 3};
constexpr RideFactors surface{2, 3, 0.5f, 1};
constexpr GroundControls upright{false, false, 1, 0, 0, 0, 0, false, 2};

void resistance() {
    const glm::vec3 velocity(3, -2, 4);
    check(ride_air_resistance(tuning, velocity, false) == glm::vec3(-21, 14, -28), "Wrong air resistance");
    check(ride_air_resistance(tuning, velocity, true) == glm::vec3(-33, 22, -44), "Wrong fall air resistance");
    GroundControls controls = upright;
    const auto sample = [&] { return ride_ground_forces(tuning, board, surface, controls, identity, {3, 0, 4}, 6); };
    const auto standing = sample();
    check(standing.resistance == glm::vec3(-25.3575f, 0, -33.81f), "Wrong load or fluid drag");
    check(standing.direction == glm::vec3(-67.5f, 0, 0), "Used total speed instead of projected speed");
    controls.squatting = true;
    check(sample().resistance == glm::vec3(-11.857501f, 0, -15.81f), "Squat scaled more than fluid drag");
    controls.falling = true;
    const auto fallen = sample();
    check(!fallen.direction && fallen.resistance == glm::vec3(-22.215002f, 0, -29.62f),
          "Fall should override surface factors, retain squat and omit direction");
    const auto slow = ride_ground_forces(tuning, board, surface, upright, identity, {0, 0, 0.0001f}, 0);
    check(slow.resistance.z == -6 * 0.0001f && slow.direction == glm::vec3(0),
          "Below the squared-speed threshold there is only fluid drag, but still a direction slot");
    const auto dry = ride_ground_forces(tuning, board, {2, 0, 0, 0}, upright, identity, {8, 28, 3}, 25);
    check(dry.resistance.x == -3.3510323f, "Lost the original inverse-root rounding");
}

void steering() {
    GroundControls controls = upright;
    const auto lateral = [&](float speed) {
        return ride_ground_forces(tuning, board, surface, controls, identity, {3, 0, 4}, speed).direction;
    };
    check(lateral(1)->x == -90 && lateral(12)->x == -45, "Cant damping extrapolated outside the speed window");
    controls.cant_angle = -1.57079637f;
    check(lateral(6)->x == -202.5f, "Negative cant reduced grip");
    controls.halfpipe = true;
    check(lateral(6)->x == -50.625f, "Halfpipe inherited standard rider scale or coefficients");
    controls.steering = 0.78539816f;
    const auto diagonal = lateral(6);
    check(diagonal && std::abs(diagonal->x - 8.4375f) < 0.0001f && std::abs(diagonal->z + 8.4375f) < 0.0001f,
          "Spin reversed or projection did not use the turned axis");
    controls.steering = 1.57079637f;
    const auto turned = lateral(6);
    check(turned && std::abs(turned->x) < 0.0001f && std::abs(turned->z + 67.5f) < 0.0001f,
          "Board side axis did not turn about the second column");
    controls.state = 6;
    controls.first_offset = -0.05f;
    controls.second_offset = 0.05f;
    check(lateral(6).has_value(), "Rejected the exact state-6 offset limit");
    controls.first_offset = -0.051f;
    check(!lateral(6), "Applied direction past negative first limit");
    controls.first_offset = 0;
    controls.second_offset = 0.051f;
    check(!lateral(6), "Applied direction past positive second limit");
    controls.state = 1;
    check(lateral(6).has_value(), "Applied state-6 cutoff in another state");
}

struct Directory {
    fs::path root;
    Directory() {
        auto pattern = (fs::temp_directory_path() / "boarder-forces-XXXXXX").string();
        if (!mkdtemp(pattern.data())) throw std::runtime_error("Cannot create force fixture");
        root = pattern;
    }
    ~Directory() { std::error_code error; fs::remove_all(root, error); }
};

void configuration() {
    Directory temp;
    const auto directory = temp.root / "Data/Characters";
    fs::create_directories(directory);
    std::ofstream(directory / "plrgencnf.txt") <<
        "normal_friction_coeff=0;board_friction_scale=1;canting_damping_end_speed=2;"
        "air_fluid_friction_coeff=7;air_fluid_friction_coeff_fall=11;normal_friction_coeff=0.125;"
        "fall_friction_factor_norm=4;fall_friction_factor_fluid=5;squat_fluid_friction_factor=0.25;"
        "board_dir_scale=1;board_friction_scale=0.5;board_friction_coeff=2;board_canting_friction_coeff=4;"
        "halfpipe_board_friction_coeff=1;halfpipe_board_canting_friction_coeff=2;"
        "canting_damping_start_speed=2;canting_damping_end_speed=10;max_canting_damping=0.5;"
        "MAX_CANTING_DAMPING=bad;Air_fluid_friction_coeff_fall=0;";
    const auto player = temp.root / "Player.txt";
    std::ofstream(player) << "mass=10;fluid_friction_coeff=3;fluid_friction_coeff=2;Fluid_friction_coeff=0;";
    std::ofstream(temp.root / "Board.txt") << "norm_friction_scale=0.5;dir_friction_scale=3;";
    const Installation game(temp.root);
    const BoardConfig installed(game, "board.txt");
    check(installed.friction.normal_scale == 0.5f && installed.friction.direction_scale == 3, "Swapped board scales");
    const RiderConfig rider(game, "player.txt");
    const auto standard = read_ride_impulse_tuning(rider, installed.speed_scale);
    check(standard.reference_speed == 20 && standard.halfpipe_reference_speed == 16, "Omitted board speed changed compensation");
    std::ofstream(temp.root / "Board.txt") <<
        "speed_compesation_scale=3; speed_compesation_scale=0.5; norm_friction_scale=0;"
        "rotate_y=1; rotate_y=2; y_offset=-0.25;";
    const BoardConfig custom(game, "Board.txt");
    const auto slower = read_ride_impulse_tuning(rider, custom.speed_scale);
    check(custom.friction.normal_scale == 0 && custom.friction.direction_scale == 1 &&
          slower.reference_speed == 10 && slower.halfpipe_reference_speed == 8 &&
          slower.reference_speed_factor == standard.reference_speed_factor &&
          slower.halfpipe_reference_speed_factor == standard.halfpipe_reference_speed_factor,
          "Board scales leaked across loads or changed the reference speed factors");
    check(custom.placement.rotation == glm::vec3(0, 2, 0) && custom.placement.y_offset == -.25f,
          "Board orientation did not use the final assignment");
    const auto report = inspect_ride_forces(game, "player.txt", 8);
    const auto& ground = report.at("ground");
    check(ground.at("resistance_x") == -28.2625f && ground.at("fall_resistance_x") == -129.05f &&
          ground.at("direction_x") == -50 && ground.at("halfpipe_direction_x") == -25 &&
          report.at("air").at("fall_resistance_x") == -88, "Diagnostic ignored installed tuning");
    const auto reject = [&](double speed) {
        try { inspect_ride_forces(game, "player.txt", speed); } catch (const std::runtime_error&) { return; }
        throw std::logic_error("Accepted invalid speed or tuning");
    };
    reject(-1);
    reject(std::numeric_limits<double>::infinity());
    reject(std::numeric_limits<float>::max());
    std::ofstream(player) << "mass=0;fluid_friction_coeff=2;";
    reject(1);
    std::ofstream(player) << "mass=10;fluid_friction_coeff=bad;fluid_friction_coeff=2;";
    reject(1);
    std::ofstream(player) << "uniform_scale=0.01;FLUID_FRICTION_COEFF=0;";
    std::ofstream(directory / "plrgencnf.txt") <<
        "canting_damping_start_speed=17;canting_damping_end_speed=35;canting_damping_end_speed=17;"
        "max_canting_damping=0.5;board_friction_scale=2;board_friction_coeff=1;";
    const auto coincident = inspect_ride_forces(game, "player.txt", 1);
    check(coincident.at("canting_damping") == .5 && coincident.at("ground").at("direction_x") == -70,
          "Coincident damping speeds must apply the lower bound to board grip");
    const CantingDamping rising(0, 0, 2);
    check(rising(0) == 1 && rising(1) == 1, "Coincident speeds selected the final factor instead of the lower bound");
    std::ofstream(directory / "plrgencnf.txt") << "air_fluid_friction_coeff=0;AIR_FLUID_FRICTION_COEFF_FALL=0;";
    const auto sparse = inspect_ride_forces(game, "player.txt", 8);
    check(sparse.at("mass") == 70 && sparse.at("fluid_friction_coeff") == 3 &&
          sparse.at("air").at("fall_resistance_x") == -96 && sparse.at("air").at("resistance_x") == 0,
          "Sparse rider files lost drag or mass, or overwrote explicit zero air resistance");
}
} // namespace

int main() {
    try { resistance(); steering(); configuration(); }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
