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
    check(motion.receive(44, warp, 0) == RemoteMotion::Delivery::ignored && motion.ready() &&
              near(motion.position(), {1.2f, 0, 0}),
          "An older recovery displaced the current rider");
    check(motion.receive(45, warp, 0) == RemoteMotion::Delivery::reset,
          "A recovery at the newest tick was treated as a same-generation repeat");
    motion.step();
    check(!motion.has_sample() && !motion.ready() && motion.position() == warp &&
              motion.velocity() == glm::vec3(0) && motion.estimated_velocity() == glm::vec3(0),
          "Same-tick recovery should display the warp with neither contact nor movement");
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

void cold_presentation() {
    RemoteRider rider;
    rider.observe_for_presentation({{0, 0, 50}, {0, 0, 1}});
    check(rider.visible_for_presentation() && rider.presented_board().position == glm::vec3(0),
          "An unreceived rider must keep the constructor's board and visibility");
}

constexpr RideBasis identity{1,0,0, 0,1,0, 0,0,1};

bool same_board(const BoardFrame& a, const BoardFrame& b) {
    return a.rotation == b.rotation && near(a.position, b.position);
}

void primed_presentation(PoseSampler& sampler) {
    RemoteRider rider;
    const RecoveryView away{{0, 0, 50}, {0, 0, 1}};
    const auto offset = glm::vec3(sampler.board_offset());
    const auto cold_feet = sampler.sample_feet({});
    RideBody cold{};
    cold.position = glm::vec3(0);
    cold.rotation = identity;
    rider.prime_presentation(sampler);
    rider.observe_for_presentation(away);
    check(!rider.has_sample() && !rider.ready() && rider.visible_for_presentation() &&
              rider.helpers_before().pose.first.first.phase == .5f &&
              rider.presented_helpers().pose.first.first.phase == 0.f &&
              same_board(rider.board_before(), {{}, identity}) &&
              same_board(rider.presented_board(), board_frame(cold, cold_feet, offset, false)),
          "A pre-packet observation must publish the initialized pose without creating a sample");

    ReplayAnimation next{};
    next.pose.first.first = {5, .6f};
    next.flip_output_z = true;
    rider.receive(10, {0, 0, 1}, identity, next, 0, false, sampler);
    rider.observe(0, away);
    const auto new_board = board_frame(rider.body(), sampler.sample_feet(next), offset, true);
    const auto held_board = board_frame(rider.body(), cold_feet, offset, true);
    for (int i = 0; i < 4; ++i) {
        rider.observe_for_presentation(away);
        check(rider.has_sample() && !rider.ready() && rider.visible_for_presentation() &&
                  rider.accepted_animation().flip_output_z &&
                  rider.presented_helpers().flip_output_z == (i == 3) &&
                  same_board(rider.presented_board(), i == 3 ? new_board : held_board) &&
                  same_board(rider.board(0), new_board),
              "The first packet reset the cold phase or changed the independent contact observer");
        if (i == 0)
            check(rider.helpers_before().pose.first.first.phase == 0.f,
                  "The first packet replaced the preceding cold skin with the neutral reset skin");
    }
}

void observed_stance(const char* directory) {
    const Installation game(directory);
    ReplayAnimation first{};
    PoseSampler sampler(game, "data/characters/akiko/plrcnf.txt", first);
    primed_presentation(sampler);
    RemoteRider rider;
    const RecoveryView away{{0, 0, 50}, {0, 0, 1}};
    rider.prime_presentation(sampler);
    rider.receive(10, {}, identity, first, 0, false, sampler);
    rider.observe_for_presentation(away);
    rider.observe(0, away);
    rider.observe(1, away);
    check(!rider.ready() && same_board(rider.board_before(), {{}, identity}),
          "A remote without a pair must retain the cold board as its previous publication");
    auto prior = rider.board(0);

    ReplayAnimation next{};
    next.pose.first.first = {5, .6f};
    next.flip_output_z = true;
    rider.receive(15, {0, 0, 1}, identity, next, 0, true, sampler);
    rider.receive(14, {5, 0, 0}, identity, first, 1, false, sampler);
    rider.receive(15, {5, 0, 0}, identity, first, 0, false, sampler);
    rider.step();
    check(rider.ready() && rider.airborne() && rider.resets() == 0 && near(rider.body().position, {0, 0, .2f}) &&
              rider.accepted_animation().flip_output_z && rider.accepted_animation().pose.first.first.index == 5 &&
              !rider.presented_helpers().flip_output_z,
          "A stale sample changed accepted drawing input, or accepted clips replaced the held skin");

    // The stance takes effect immediately, but only a visible observer
    // advances from phase one to a fresh set of local attachment points.
    const auto offset = glm::vec3(sampler.board_offset());
    const auto next_feet = sampler.sample_feet(next);
    const auto held = board_frame(rider.body(), sampler.sample_feet(first), offset, true);
    const auto fresh = board_frame(rider.body(), next_feet, offset, true);
    for (int i = 0; i < 4; ++i) {
        rider.observe_for_presentation({});
        rider.observe(0, {});
        rider.observe(1, away);
        const auto visible = rider.board(0), hidden = rider.board(1);
        check(same_board(rider.board_before(), prior) && !rider.helpers_before().flip_output_z,
              "Remote effects read the just-published board or the incoming helper pose");
        prior = visible;
        const auto& expected = i == 3 ? fresh : held;
        check(visible.rotation == expected.rotation && near(visible.position, expected.position) &&
                  hidden.rotation == held.rotation && near(hidden.position, held.position),
              "Remote board lost the latest stance or advanced the wrong observer's helper clock");
    }
    auto unreflected = next;
    unreflected.flip_output_z = false;
    const auto marker = sampler.sample_feet(unreflected).left_helper;
    check(near(sampler.sample_feet(rider.presented_helpers()).left_helper, {marker.x, marker.y, -marker.z}),
          "The held information skin did not apply the sampled stance's output reflection");

    rider.step();
    rider.observe_for_presentation(away);
    check(!rider.visible_for_presentation() && rider.effects_before() && !rider.effects_enabled() &&
              same_board(rider.board_before(), prior) &&
              rider.helpers_before().flip_output_z && rider.presented_helpers().flip_output_z &&
              !near(rider.presented_board().position, prior.position),
          "A hide edge must republish the board and close effects after the preceding skin is read");
    rider.receive(18, {0, 0, 2}, identity, first, 0, false, sampler);
    for (int i = 0; i < 12; ++i) {
        rider.step();
        const auto frame = board_frame(rider.body(), next_feet, offset, false);
        rider.observe_for_presentation(away);
        check(!rider.effects_before() && !rider.effects_enabled() && rider.presented_helpers().flip_output_z &&
                  same_board(rider.presented_board(), frame),
              "A hidden update spent the helper cadence or used the held rather than accepted stance");
    }
    for (int i = 0; i < 4; ++i) {
        rider.observe_for_presentation({});
        check(rider.visible_for_presentation() && rider.effects_enabled() && rider.effects_before() == (i != 0) &&
                  rider.presented_helpers().flip_output_z == (i != 3),
              "Re-entry did not resume the held helper phase or applied the cone edge out of order");
    }

    rider.observe_for_presentation(away);
    prior = rider.presented_board();
    rider.receive(18, {4, 1, 2}, identity, first, 1, false, sampler);
    rider.observe_for_presentation({});
    const auto warped = rider.presented_board();
    const auto expected = board_frame(rider.body(), sampler.sample_feet(first), offset, false);
    check(!rider.has_sample() && !rider.ready() && !rider.airborne() && rider.resets() == 1 &&
              same_board(warped, expected),
          "An off-camera recovery retained the previous stance or helper phase");
    check(!rider.visible_for_presentation() && rider.effects_before() && rider.effects_enabled() &&
              same_board(rider.board_before(), prior) && !rider.helpers_before().flip_output_z &&
              rider.helpers_before().pose.first.first.phase == .5f,
          "Recovery did not reopen effects and restore neutral helpers independently of cone and board");

    rider.receive(25, {4, 1, 2}, identity, next, 1, true, sampler);
    rider.observe_for_presentation(away);
    check(rider.has_sample() && !rider.ready() && rider.accepted_animation().flip_output_z &&
              !rider.presented_helpers().flip_output_z && !rider.visible_for_presentation() && rider.effects_enabled(),
          "The first fresh timestamp did not restore drawing input independently of cone and held helpers");
    rider.receive(30, {4, 1, 2}, identity, next, 1, true, sampler);
    rider.step();
    rider.observe_for_presentation(away);
    check(rider.ready() && !rider.visible_for_presentation() && rider.effects_before() && rider.effects_enabled(),
          "A matching hidden cone closed reopened effects without an edge");

    rider.observe_for_presentation({});
    prior = rider.presented_board();
    rider.receive(35, {0, 0, 2}, identity, next, 2, false, sampler);
    rider.observe_for_presentation(away);
    check(!rider.has_sample() && rider.visible_for_presentation() && rider.effects_before() && rider.effects_enabled() &&
              same_board(rider.board_before(), prior) && rider.presented_helpers().flip_output_z,
          "A visible recovery spent the cone latch or did not publish its reflected helpers");

    // Reacquire generation 2 before the next recovery. The packet that
    // invalidated the timestamps did not establish a new baseline.
    rider.receive(37, {0, 0, 2}, identity, next, 2, false, sampler);
    rider.observe_for_presentation(away);
    prior = rider.presented_board();
    // This batch reaches its first hidden paint without an intermediate
    // unpaired presentation to refresh the attachment points.
    for (unsigned tick : {40u, 45u, 50u}) rider.receive(tick, {4, 1, 2}, identity, next, 3, false, sampler);
    rider.step();
    rider.observe_for_presentation(away);
    const auto reset_feet = sampler.sample_feet(sampler.helper_animation(std::nullopt));
    check(rider.resets() == 3 && rider.ready() && !rider.visible_for_presentation() &&
              same_board(rider.board_before(), prior) &&
              same_board(rider.presented_board(), board_frame(rider.body(), reset_feet, offset, true)),
          "A hidden first observation after batched recovery lost the neutral board attachment");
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
    cold_presentation();
    limits();
    for (int i = 1; i < argc; ++i) observed_stance(argv[i]);
}
