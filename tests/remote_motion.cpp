#include "remote_motion.hpp"
#include "pose.hpp"
#include "remote_rider.hpp"
#include "rival_pilot.hpp"
#include <cmath>
#include <stdexcept>

namespace {
using namespace boarder;

void check(bool condition, const char* reason) {
    if (!condition) throw std::runtime_error(reason);
}

bool near(glm::vec3 actual, glm::vec3 expected) {
    for (int axis = 0; axis < 3; ++axis)
        if (!(std::abs(actual[axis] - expected[axis]) < .00001f)) return false;
    return true;
}

void sample_order() {
    RemoteMotion motion{};
    const glm::vec3 start{2, -4, 8}, end{3, -4.5f, 8.25f};
    motion.receive(100, start);
    motion.receive(100, end);
    motion.receive(99, end);
    motion.step();
    check(!motion.ready() && motion.position() == start && motion.velocity() == glm::vec3(0),
          "A stale or repeated tick supplied a second sample");

    motion.receive(105, end);
    check(motion.ready() && motion.position() == end && motion.velocity() == glm::vec3(0) &&
              near(motion.estimated_velocity(), {20, -10, 5}),
          "Receive should supply sound speed without advancing collision velocity");
    motion.step();
    check(motion.weight() == .2f && near(motion.position(), {2.2f, -4.1f, 8.05f}),
          "First paired step did not use the older tick plus one");
    check(near(motion.velocity(), {2, -1, .5f}), "Expected a tenth of the 100 Hz estimate");
    motion.receive(105, start);
    motion.receive(102, start);
    motion.step();
    check(std::abs(motion.weight() - .40200043f) < .0000001f && near(motion.velocity(), {3.8f, -1.9f, .95f}),
          "Missing samples should preserve the estimate and advance the corrected clock");

    motion.receive(110, end);
    motion.step();
    check(motion.weight() < 0 && motion.estimated_velocity() == glm::vec3(0) &&
              near(motion.velocity(), {3.42f, -1.71f, .855f}),
          "Stationary sample should silence movement before collision velocity decays");
}

void zero_tick_and_reset() {
    RemoteMotion motion{};
    motion.receive(0, {1, 0, 0});
    motion.receive(4, {2, 0, 0});
    motion.step();
    check(motion.weight() == 0 && motion.position().x == 1 && motion.velocity().x == 2.5f,
          "Clock at tick zero should correct without incrementing");
    motion.step();
    check(std::abs(motion.weight() - .2525f) < .0000001f, "Clock stuck at tick zero");
    motion = {};
    motion.receive(0, {5, 0, 0});
    motion.step();
    check(!motion.ready() && motion.position().x == 5 && motion.velocity() == glm::vec3(0),
          "Reset retained a previous sample or velocity");
}

void recovery_order() {
    RemoteMotion motion;
    motion.receive(40, {1, 0, 0}, 3);
    motion.receive(45, {2, 0, 0}, 7);
    motion.step();
    check(motion.ready() && near(motion.velocity(), {2, 0, 0}), "Only two recovery bits belong to the sample");
    const glm::vec3 warp{100, 2, 1};
    for (unsigned tick : {44u, 45u})
        check(motion.receive(tick, warp, 0) == RemoteMotion::Delivery::ignored && motion.ready() &&
                  near(motion.position(), {1.2f, 0, 0}),
              "An obsolete recovery displaced the current rider");
    motion.receive(50, warp, 0);
    motion.step();
    check(!motion.ready() && motion.position() == warp && motion.velocity() == glm::vec3(0) &&
              motion.estimated_velocity() == glm::vec3(0),
          "Recovery should display the warp with neither contact nor movement");
    motion.receive(55, {5, 0, 0}, 1);
    check(!motion.ready(), "Recovery packet counted as the first fresh timestamp");
    motion.receive(60, {6, 0, 0}, 1);
    motion.step();
    check(motion.ready() && near(motion.position(), {5.2f, 0, 0}) && near(motion.velocity(), {2, 0, 0}),
          "New generation inherited timing or velocity from before the recovery");
}

void board_attachment() {
    RideBody rider{};
    rider.position = {3, 4, 5};
    rider.rotation = {0,0,1, 0,1,0, -1,0,0};
    RideLegPose helpers{};
    helpers.left_helper = {0, 0, 1};
    helpers.right_helper = {0, 0, -1};
    helpers.triangle = {1, 0, 0};
    const glm::vec3 offset{.5f, .25f, .125f};
    const auto forward = board_frame(rider, helpers, offset, false);
    const auto reversed = board_frame(rider, helpers, offset, true);
    // With the same cached feet, the new flip reverses the span before
    // taking the cross products. Both board Y and Z change, but X does not.
    check(near(forward.position, {3.125f, 4.25f, 4.5f}) && near(reversed.position, {2.875f, 3.75f, 4.5f}) &&
              forward.rotation[2] > .9999f && reversed.rotation[2] < -.9999f,
          "Board offset did not follow the current world basis and stance");
}

void observed_stance(const char* directory) {
    const Installation game(directory);
    ReplayAnimation first{};
    PoseSampler sampler(game, "data/characters/akiko/plrcnf.txt", first);
    constexpr RideBasis identity{1,0,0, 0,1,0, 0,0,1};
    RemoteRider rider;
    const RecoveryView away{{0, 0, 50}, {0, 0, 1}};
    rider.receive(10, {}, identity, first, 0, false, sampler);
    rider.observe(0, away);
    rider.observe(1, away);

    ReplayAnimation next{};
    next.pose.first.first = {5, .6f};
    next.flip_output_z = true;
    rider.receive(15, {0, 0, 1}, identity, next, 0, true, sampler);
    rider.receive(14, {5, 0, 0}, identity, first, 1, false, sampler);
    rider.step();
    check(rider.ready() && rider.airborne() && rider.resets() == 0 && near(rider.body().position, {0, 0, .2f}),
          "A stale sample changed the displayed pose or recovery generation");

    // The stance takes effect immediately, but only a visible observer
    // advances from phase one to a fresh set of local attachment points.
    const auto offset = glm::vec3(sampler.board_offset());
    const auto held = board_frame(rider.body(), sampler.sample_feet(first), offset, true);
    const auto fresh = board_frame(rider.body(), sampler.sample_feet(next), offset, true);
    for (int i = 0; i < 4; ++i) {
        rider.observe(0, {});
        rider.observe(1, away);
        const auto visible = rider.board(0), hidden = rider.board(1);
        const auto& expected = i == 3 ? fresh : held;
        check(visible.rotation == expected.rotation && near(visible.position, expected.position) &&
                  hidden.rotation == held.rotation && near(hidden.position, held.position),
              "Remote board lost the latest stance or advanced the wrong observer's helper clock");
    }
    rider.receive(20, {4, 1, 2}, identity, first, 1, false, sampler);
    rider.observe(0, away);
    const auto warped = rider.board(0);
    const auto expected = board_frame(rider.body(), sampler.sample_feet(first), offset, false);
    check(!rider.ready() && !rider.airborne() && rider.resets() == 1 &&
              warped.rotation == expected.rotation && near(warped.position, expected.position),
          "An off-camera recovery retained the previous stance or helper phase");
}

void limits() {
    RemoteMotion motion{};
    motion.receive(10, {0, 0, 0});
    motion.receive(12, {3, 0, -4});
    check(near(motion.estimated_velocity(), {25.02f, 0, -33.36f}), "Material speed bypassed the sample limit");
    motion.step();
    check(near(motion.velocity(), {2.502f, 0, -3.336f}), "Speed limit must preserve direction before filtering");
    for (int i = 0; i < 60; ++i) motion.step();
    check(motion.weight() == 15 && motion.position() == glm::vec3(45, 0, -60),
          "Forward extrapolation must stop 30 ticks from the older sample, independent of speed limiting");

    motion.receive(150, {10, 0, 0});
    motion.receive(155, {11, 0, 0});
    motion.step();
    check(motion.weight() == -6 && motion.position() == glm::vec3(4, 0, 0),
          "Late clock must extrapolate backward by at most 30 ticks");
}
} // namespace

int main(int argc, char** argv) {
    sample_order();
    zero_tick_and_reset();
    recovery_order();
    board_attachment();
    limits();
    for (int i = 1; i < argc; ++i) observed_stance(argv[i]);
}
