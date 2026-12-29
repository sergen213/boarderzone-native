#include "ride_finish.hpp"
#include "halfpipe.hpp"
#include "installation.hpp"
#include "trick_tracker.hpp"

#include <array>
#include <cmath>
#include <fstream>
#include <iostream>
#include <limits>
#include <random>
#include <stdexcept>

namespace {
using namespace boarder;
constexpr RideBasis identity{1, 0, 0, 0, 1, 0, 0, 0, 1};

void check(bool condition, const char* reason) {
    if (!condition) throw std::logic_error(reason);
}

bool close(float actual, float expected) {
    return std::abs(actual - expected) < 1e-5f;
}

struct Step {
    HeightField terrain{8, 8, 1, std::vector<float>(64, 0)};
    RideBody body{{4, -1, 4}, {0, 0, 100}, {}, identity, identity, .02f};
    glm::vec3 previous{4, -.875f, 4};
    RideVelocity velocity{{3, 4, 0}, {1, 2, 3}, {0, -3, 4}};
    RideFinishTuning tuning{{.4f, .85f, .04f, 250}, 50, .3f, 1, 2.5f};
    BoardContact contact{};
    RideFinish state{};

    void finish(RideJump jump, RideEvent event = {}) {
        finish_ride(body, velocity, previous, state, terrain, contact, tuning, jump, event);
    }
};

void no_jump() {
    Step s;
    s.body.rotation[4] = 2;
    s.contact.no_contact = false;
    s.state.clearance = .875f;
    s.finish({false, 1, 1, 1});
    check(s.body.position.y == -1 && s.previous.y == -.875f, "closed movement gate shifted poses");
    check(s.body.momentum.y == 0 && s.velocity.angular.x == 1, "closed gate applied a stale pulse");
    check(s.state.speed == 5 && !s.state.no_contact, "speed must follow corrected velocity, not momentum");
    check(s.state.previous_clearance == .875f && s.state.clearance == 1, "lost previous terrain clearance");
    check(close(s.state.support_force, 150) && s.state.acceleration == 5, "load must use normalized down");
    check(close(s.state.smoothed_acceleration.y, -.06f), "jump feedback did not accumulate");
}

void banked_support_load() {
    Step s;
    s.body.rotation = {1, 1, 0, -1, 1, 0, 0, 0, 1};
    s.velocity.acceleration = {1, -0x1.000002p0f, 0};
    s.finish({});
    // On this bank the two products are one float step apart after rounding.
    check(s.state.support_force == 0x1.9p-19f, "support load retained unrounded X and Y products");
}

void tap() {
    Step s;
    s.velocity.acceleration = {};
    JumpCharge charge;
    charge.step(s.tuning.jump, JumpInput::held);
    for (int tick = 0; tick < 5; ++tick) {
        const float pulse = charge.step(s.tuning.jump, tick == 0 ? JumpInput::released : JumpInput::deferred);
        s.finish({charge.pending > 0 || pulse > 0, pulse, 0, 0});
        if (tick < 4) check(s.body.momentum.y == 0 && s.state.speed == 5, "lift caused a premature impulse");
    }
    check(close(s.body.position.y, -1.375f) && close(s.previous.y, -1.25f), "shift both poses through transfer");
    check(close(s.state.clearance, 1.375f) && close(s.state.previous_clearance, 1.3f), "clearance before lift");
    check(s.state.no_contact && s.body.momentum.y == -175, "airborne transfer must still fire");
    check(close(s.velocity.linear.y, -3.5f) && close(s.state.speed, std::sqrt(16.25f)), "stale transfer velocity");
    check(close(s.state.published_velocity.y, -3.5f), "landing prediction missed the transfer impulse");
    check(close(s.state.acceleration, 3.5f) && close(s.state.smoothed_acceleration.y, -.07f), "missing impulse feedback");
}

void transfer_gate() {
    Step s;
    TrickTracker judge;
    const RideEvent event{nullptr, &judge};
    s.finish({false, 1, 1, 1}, event);
    for (float pulse : {0.f, -1.f, std::numeric_limits<float>::quiet_NaN()})
        s.finish({true, pulse, 1, 1}, event);
    check(close(s.body.position.y, -1.225f) && close(s.previous.y, -1.1f), "lift must precede the pulse test");
    check(s.body.momentum == glm::vec3(0, 0, 100) && s.body.angular_momentum == glm::vec3(0) &&
          judge.hits().empty(), "nonpositive or unordered pulse transferred momentum or started a trick");

    s.finish({true, .7f, 0, 0}, event);
    const auto hits = judge.hits();
    check(hits.size() == 1 && hits.front().samples == 2 && close(hits.front().height, 1.3f),
          "the transfer tick must count as the first air sample after lift");
}

void consecutive_wall_landings() {
    struct Fixture {
        fs::path root = fs::temp_directory_path() / ("boarderzone-pipe-score-" + std::to_string(std::random_device{}()));
        Fixture() {
            if (!fs::create_directory(root)) throw std::runtime_error("Cannot create Halfpipe score fixture");
        }
        ~Fixture() { std::error_code ec; fs::remove_all(root, ec); }
    } fixture;
    fs::create_directories(fixture.root / "data/characters");
    std::ofstream(fixture.root / "data/characters/plrgencnf.txt") << "hjf_p_factor=-1;";
    std::ofstream(fixture.root / "object_data.txt") <<
        "Fixplane_Point { loc={1,0,7}; }; Fixplane_Point { loc={1,0,1}; };"
        "Fixplane_Point { loc={7,0,1}; }; Fixplane_Point { loc={7,0,7}; };";

    Step s;
    HalfpipeRide pipe(Installation(fixture.root), "", s.terrain, 64);
    TrickTracker tracker;
    // Village Halfpipe weights, with a flat surface and two finite test walls.
    const TrickJudge judge{
        .halfpipe = true, .bigair = {},
        .non_rotation = {.p180 = 0, .alley_oop = 2.5f, .flip = 0, .grab = 5.5f,
                         .to_fakie = 1.5f, .offset = 1, .landing = 1.5f},
        .rotation = {.p180 = .75f, .alley_oop = 1.15f, .flip = 1.5f, .grab = 3, .landing = 2},
        .pipe_amplitude = {.max_height = 12.5f, .height_offset = .5f}, .min_rot_hits = 3, .min_non_rot_hits = 2,
    };
    tracker.begin_tick(judge, 0, false);
    const auto jump = [&](float x, const RideBasis& rotation, glm::vec3 travel) {
        s.body.position = {x, -1, 4};
        s.body.rotation = rotation;
        s.body.inverse_mass = 1.f / 64;
        s.body.momentum = travel * 64.f;
        s.finish({true, 1, 0, 0}, {&pipe, &tracker});
    };
    jump(1, identity, {0, 0, 1});
    for (int i = 0; i < 60; ++i) tracker.air(4.5f, identity, {});
    tracker.landing(1);

    // On this sideways launch the X and Z products cancel before rounding.
    // Rounding Z, as in G 1009b84d, makes forward speed negative rather than positive.
    constexpr float diagonal = 0x1.6a09e6p-1f;
    constexpr RideBasis yawed{diagonal, 0, diagonal, 0, 1, 0, -diagonal, 0, diagonal};
    jump(7, yawed, {1.1f, 0, -1.1f});
    for (int i = 0; i < 60; ++i) tracker.air(7, identity, {0, 8, 0});
    tracker.landing(1);

    const auto hits = tracker.hits();
    check(hits.size() == 2 && hits[0].side == 1 && hits[1].side == 2 &&
          !hits[0].fakie && hits[0].half_turns == -1 && hits[1].fakie &&
          hits[1].half_turns == -2 && hits[1].alley_oop,
          "Sideways wall takeoff must make the second forward landing a fakie rotation");
    const auto score = judge_tricks(judge, hits);
    // US/EU G 100ac5b0 components and 100855c3 total for these two hits.
    check(score.components == std::array{5.f, 2.5f, 4.65f, 1.43000007f} && score.total == 13.58f,
          "Consecutive wall landings must retain the original Halfpipe breakdown and total");
}

void spin_and_flip() {
    Step s;
    s.body.rotation = {0, -1, 0, 1, 0, 0, 0, 0, 1};
    s.state.smoothed_acceleration = {4, 0, 0};
    s.finish({true, 1, .5f, 1});
    check(close(s.body.position.x, 4.075f) && close(s.previous.x, 4.075f), "lift ignored board orientation");
    check(s.body.momentum.x == 150 && s.body.momentum.y == 0, "projection must use prior acceleration");
    check(s.velocity.angular == glm::vec3(-25, 125, 0), "spin and flip axes or velocity publication order");
    const auto momentum = s.body.angular_momentum;
    check(close(std::hypot(momentum.x, momentum.y), 100) && close(momentum.x / momentum.y, -.2f),
          "angular momentum must be capped after both impulses");
    s.velocity.angular = angular_velocity(s.body);
    check(s.state.published_angular_velocity == glm::vec3(-25, 125, 0),
          "recomputing capped velocity changed the published launch spin");
    s.finish({});
    check(s.state.published_angular_velocity == s.velocity.angular &&
          close(std::hypot(s.velocity.angular.x, s.velocity.angular.y), 100),
          "ordinary ticks must replace the published spin");
}
} // namespace

int main() try {
    no_jump();
    banked_support_load();
    tap();
    transfer_gate();
    consecutive_wall_landings();
    spin_and_flip();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
