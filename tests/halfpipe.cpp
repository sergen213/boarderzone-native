#include "halfpipe.hpp"
#include "installation.hpp"
#include <cmath>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>

namespace {
using namespace boarder;
void require(bool ok, const char* reason) {
    if (!ok) throw std::runtime_error(reason);
}

void bounds() {
    const PipeWall wall({5, 1002, 100}, {5, -82, 0});
    require(std::abs(wall.distance({8, 750, 50}) - 3) < .0001f &&
            std::abs(wall.distance({4, -500, 50}) + 1) < .0001f, "Wall normal must ignore authored Y");
    require(wall.distance({5, 0, -.4f}) == 0 && wall.distance({5, 0, -.6f}) > 1000,
            "Projection at the end of a wall must respect the 1.01 distance ratio");
    bool rejected = false;
    try { PipeWall invalid({5, 1, 5}, {5, 2, 5}); }
    catch (const std::runtime_error&) { rejected = true; }
    require(rejected, "Vertical pair must not produce an infinite wall");
}

void wall_assist(HalfpipeRide& pipe) {
    // The unpaired third marker leaves the second wall at (2,0,0)..(3,0,0).
    const auto launch = pipe.takeoff({2.5f, -8, 3.59f});
    require(launch.side == 2 && launch.normal == glm::vec3(0,0,1) &&
            pipe.takeoff({2.5f, -8, 3.6f}).side == 0 && pipe.takeoff({2.5f, -8, -3.6f}).side == 0,
            "Missing wall pairs retain the finite unit segment with a strict launch band");
    pipe.reset();
    constexpr RideBasis identity{1,0,0,0,1,0,0,0,1};
    RideBody body{{2.5f,-15.5f,-2}, {}, {}, identity, identity, 1.f / 60};
    RideVelocity velocity{};
    RideImpulseInputs inputs{};
    inputs.airborne = true;
    pipe.before_turn(body, velocity, {}, inputs);
    require(std::abs(velocity.linear.z - 2) < .0001f && pipe.balance_target({}) == glm::vec3(0,0,-1),
            "The negative edge must apply a restoring impulse and set the opposite wall target");

    // Vertical flight alone has no landing heading. The previous wall
    // supplies one even on the first tick outside both wall bands.
    pipe.takeoff(body.position);
    pipe.save_motion({});
    body.position.z = 5;
    pipe.before_turn(body, velocity, {}, inputs);
    require(body.angular_momentum.x < 0 && pipe.balance_target({}) == glm::vec3(0),
            "Landing prediction must use the old wall before releasing it");
    pipe.landed();
    body.position.z = 2;
    body.angular_momentum = {};
    pipe.before_turn(body, velocity, {}, inputs);
    require(std::abs(velocity.linear.z + 2) < .0001f && body.angular_momentum == glm::vec3(0),
            "The positive edge must still center the rider after landing cancels prediction");
}

void marker_pairs(const fs::path& root, const HeightField& flat) {
    const auto path = root / "object_data.txt";
    std::ofstream(path) <<
        "Fixplane_Point { offset={10,7,10}; };"
        "Fixplane_Point { loc={8,99,0}; offset={2,0,0}; };"
        "Fixplane_Point { loc={12,0,0}; }; Fixplane_Point { loc={12,0,10}; };"
        "Fixplane_Point { loc={40,0,0}; }; Fixplane_Point { loc={40,0,10}; };";
    const Installation game(root);
    HalfpipeRide pipe(game, "", flat, 60);
    const auto overlap = pipe.takeoff({11,0,5});
    const auto second = pipe.takeoff({15,0,5});
    require(overlap.side == 1 && overlap.normal.x > .99f && second.side == 2 && second.normal.x < -.99f &&
            pipe.takeoff({40,0,5}).side == 0,
            "Offset-only markers must start at zero and the first two ordered pairs must win");

    // 65538 markers leave one complete pair after the original word mask.
    {
        std::ofstream extra(path, std::ios::app);
        for (unsigned i = 6; i < 65538; ++i) extra << "Fixplane_Point{};";
    }
    HalfpipeRide wrapped(game, "", flat, 60);
    require(wrapped.takeoff({11,0,5}).side == 1 && wrapped.takeoff({15,0,5}).side == 0 &&
            wrapped.takeoff({2.5f,0,0}).side == 2,
            "The marker count must wrap before selecting complete wall pairs");
}

void forecast() {
    struct Fixture {
        fs::path root = fs::temp_directory_path() / ("boarderzone-pipe-" + std::to_string(std::random_device{}()));
        Fixture() {
            if (!fs::create_directory(root)) throw std::runtime_error("Cannot create halfpipe fixture");
        }
        ~Fixture() { std::error_code ec; fs::remove_all(root, ec); }
    } fixture;
    fs::create_directories(fixture.root / "data/characters");
    std::ofstream(fixture.root / "data/characters/plrgencnf.txt") <<
        "hjf_p_factor=-2; hjf_p_factor=-1; HJF_P_FACTOR=0; hjf_d_factor=-1;"
        "hjf_plane_pos_width=1; hjf_plane_pos_width=2; hjf_plane_neg_width=2;";
    std::ofstream(fixture.root / "object_data.txt") <<
        "Fixplane_Point { loc={10,0,100}; }; Fixplane_Point { loc={10,0,0}; };"
        "Fixplane_Point { loc={40,0,60}; };";

    // Use a flat plane away from the wall to isolate the angular impulse.
    // The initial drop reaches the plane at 1.4 s but not 1.2 s.
    const HeightField flat{8, 8, 16, std::vector<float>(64, 0)};
    HalfpipeRide pipe(Installation(fixture.root), "", flat, 60);
    wall_assist(pipe);
    marker_pairs(fixture.root, flat);
    constexpr RideBasis identity{1,0,0,0,1,0,0,0,1};
    const auto impulse = [&](float y, glm::vec3 velocity) {
        RideBody body{{50,y,50}, velocity * 60.f, {}, identity, identity, 1.f / 60};
        RideVelocity motion{velocity, {}};
        RideImpulseInputs inputs{};
        inputs.airborne = true;
        pipe.reset();
        pipe.takeoff(body.position);
        pipe.save_motion(motion);
        pipe.before_turn(body, motion, {}, inputs);
        return body.angular_momentum;
    };
    // Independent scalar evaluation of the two candidate matrices for
    // identity rotation, zero spin, and the original x87 store boundaries.
    require(impulse(-15.5f, {3,0,11}) == glm::vec3(-2.52529907f, .506498098f, .338192612f),
            "Landing direction rounded the later gravity interval too early");
    require(impulse(-15.5f, {12,0,-11}) == glm::vec3(2.07936192f, -1.60520482f, .914732754f),
            "The opposite stance must normalize its own lateral axis");
    // Pure lateral travel ties the two quaternion scalars. G 10080aec
    // selects the second stance for either sign of travel.
    require(impulse(-15.5f, {10,0,0}) == glm::vec3(1.86092448f, -2.65761399f, 1.86092448f) &&
            impulse(-15.5f, {-10,0,0}) == glm::vec3(1.86092448f, 2.65761399f, -1.86092448f),
            "An equal landing angle must favor the opposite stance");
    // At 0.2 s the board can align; all shorter samples are too vertical.
    require(impulse(0, {0,-4,.0001f}) == glm::vec3(5.01024055f, 0, 0),
            "A near-vertical sample erased the last valid landing correction");
    require(impulse(0, {0,-4,0}) == glm::vec3(0), "Vertical flight inherited a previous jump's torque");
    // At 60 and 61 ms both displacements round to the same float.
    require(impulse(0, {0,-1.18701f,0}) == glm::vec3(0),
            "Coincident forecast samples must not inject an undefined angular impulse");
}

void installed(const char* root) {
    const Installation game(root);
    const auto terrain = read_terrain(game, "data/levels/forest/halfpipe/resource_config.txt");
    HalfpipeRide pipe(game, "data/levels/forest/halfpipe/easy/", terrain, 60);
    require(pipe.takeoff({93.35f, 0, 160}).side == 1 && pipe.takeoff({117.85f, 0, 160}).side == 2 &&
            pipe.takeoff({97, 0, 160}).side == 0 && pipe.takeoff({93.35f, 0, 60}).side == 0,
            "Only the two finite Forest wall pairs qualify for amplitude");
    pipe.reset();
    RideBody rider{{93.85f, 0, 160}, {120,0,0}, {}, {1,0,0,0,1,0,0,0,1}, {}, 1.f/60};
    RideVelocity speed{{2,0,0}, {}};
    GroundControls controls{};
    controls.falling = true;
    RideImpulseInputs inputs{};
    inputs.airborne = true;
    const glm::vec3 down(0, 1, 0);
    pipe.before_turn(rider, speed, controls, inputs);
    require(std::abs(speed.linear.x + .5f) < .001f && pipe.balance_target(down).x < -.99f,
            "A falling rider still gets a center impulse and a negative wall target");
    rider.position.x = 105;
    inputs.airborne = false;
    pipe.before_turn(rider, speed, controls, inputs);
    require(pipe.balance_target(down).x < -.99f, "Grounded update must retain the last wall");
    inputs.airborne = true;
    pipe.before_turn(rider, speed, controls, inputs);
    require(pipe.balance_target(down) == down, "Riding away must release the wall");
}
} // namespace

int main(int argc, char** argv) try {
    bounds();
    forecast();
    for (int i = 1; i < argc; ++i) installed(argv[i]);
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
