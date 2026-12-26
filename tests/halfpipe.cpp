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
        "hjf_p_factor=-1; hjf_d_factor=-1; hjf_plane_pos_width=2; hjf_plane_neg_width=2;";
    std::ofstream(fixture.root / "object_data.txt") <<
        "Fixplane_Point { loc={5,0,100}; }; Fixplane_Point { loc={5,0,0}; };";

    // Use a flat plane away from the wall to isolate the angular impulse.
    // The initial drop reaches the plane at 1.4 s but not 1.2 s.
    const HeightField flat{8, 8, 16, std::vector<float>(64, 0)};
    HalfpipeRide pipe(Installation(fixture.root), "", flat, 60);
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
