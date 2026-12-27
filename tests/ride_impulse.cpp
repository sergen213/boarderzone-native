#include "ride_impulse.hpp"
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace boarder;
using glm::vec3;

void check(bool ok, const char* message) { if (!ok) throw std::logic_error(message); }

constexpr RideBasis identity{1, 0, 0, 0, 1, 0, 0, 0, 1};
constexpr RideImpulseTuning tuning{10, .25f, 16, .5f, .5f, 2, .25f, 8, 3, 6, .5f, 50, 10};
const RideForceTuning forces{8, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, {2, 10, .5f}};

struct Rider {
    RideBody body{{}, {}, {}, identity, identity, .125f};
    RideVelocity velocity{};
    RideImpulseState state{};
    GroundControls controls{false, false, 1, 0, 0, 0, 0, false, 1};
    RideImpulseInputs inputs{6, false, false, false, 0, {0, 1, .5f}, 12, false, 0};

    auto step() { return prepare_ride_impulses(body, velocity, state, tuning, forces, controls, inputs); }
};

void rival_brake() {
    check(rival_brake_impulse({3, 0, -4}, 60, -5) == vec3(0), "Negative brake accelerated a rival");
    check(rival_brake_impulse({3, 0, -4}, 60, std::numeric_limits<float>::quiet_NaN()) == vec3(0),
          "Unordered brake contaminated rival momentum");
    // Stored squares tie at FLT_EPSILON; the unrounded travel direction
    // would still apply a full brake impulse against this tiny velocity.
    const vec3 boundary(0, 0x1.000002p-12f, 0x1.fffffcp-13f);
    check(rival_brake_impulse(boundary, 60, 5) == vec3(0), "Brake below the normalization threshold");
    const auto impulse = rival_brake_impulse({3, 0, -4}, 60, 5);
    check(std::abs(impulse.x + 1.8f) < .001f && impulse.y == 0 && std::abs(impulse.z - 2.4f) < .001f,
          "AI brake did not oppose travel with the mass-scaled 10 ms impulse");
}

void push() {
    check(can_start_push(tuning, 7, false, true, false) && !can_start_push(tuning, 8, false, true, false) &&
          !can_start_push(tuning, 7, true, true, false) && !can_start_push(tuning, 7, false, true, true) &&
          !can_start_push(tuning, 7, false, false, false), "Incorrect start-push eligibility");
    float elapsed = 0;
    for (int i = 0; i < 51; ++i) {
        check(!release_ride_push(elapsed, 10), "Applied a push before the state timer crossed the threshold");
        elapsed += .01f;
    }
    check(!release_ride_push(.5f, 10) && !release_ride_push(elapsed, 1) && release_ride_push(elapsed, 10),
          "Push release ignored timer equality or animation synchronization");
    Rider rider;
    rider.body.rotation = {0, 0, 1, 0, 1, 0, -1, 0, 0};
    rider.body.momentum.x = 16;
    rider.inputs.reversed = rider.inputs.release_push = true;
    rider.step();
    check(rider.body.momentum == vec3(-8, 0, 0) && rider.velocity.linear == vec3(-1, 0, 0),
          "Release must add a signed forward impulse, not set speed");
}

void speed_compensation() {
    Rider rider;
    rider.body.momentum = {40, 0, 0};
    rider.velocity.linear = {0, 3, 4};
    rider.inputs.airborne = true;
    rider.step();
    check(std::abs(rider.body.momentum.x - 50) < .0001f && rider.body.momentum.y == 0 &&
          rider.body.momentum.z == 0 && rider.velocity.linear == vec3(0, 3, 4),
          "Compensation must use momentum direction and velocity length without updating drag velocity");
    rider.body.momentum.x = 40;
    rider.controls.state = 6;
    rider.controls.first_offset = -.06f;
    rider.step();
    check(rider.body.momentum.x == 40, "State-six steering gate did not block speed compensation");
    rider.controls.state = 1;
    rider.velocity.linear.y = -3;
    rider.step();
    check(rider.body.momentum.x == 40, "Compensated uphill motion");
}

void halfpipe() {
    for (bool airborne : {false, true}) {
        Rider rider;
        rider.controls.halfpipe = true;
        rider.inputs.airborne = airborne;
        rider.body.momentum = {0, 0, -40};
        rider.velocity.linear = {0, 3, 4};
        rider.body.angular_momentum = {0, 0, 2};
        rider.step();
        check(std::abs(rider.body.momentum.z + 84) < .0001f && rider.velocity.linear == vec3(0, 3, 4),
              "Halfpipe compensation must use both course settings even away from a wall");
        check(rider.velocity.angular.z == 2 && rider.body.angular_momentum.z == 2 * (airborne ? .9954f : .95f),
              "Halfpipe spin must decay after the velocity update at the contact-dependent rate");

        rider.body.momentum.z = -40;
        rider.velocity.linear.y = 0;
        rider.step();
        check(rider.body.momentum.z == -40, "Halfpipe compensated horizontal travel");
        rider.velocity.linear.y = 3;
        rider.controls.falling = true;
        rider.step();
        check(rider.body.momentum.z == -40, "Halfpipe compensated a falling rider");
    }
}

void steering() {
    Rider rider;
    rider.controls.steering = .5f;
    rider.controls.falling = true;
    rider.step();
    check(rider.velocity.angular == vec3(0, .75f, 0) && rider.body.angular_momentum == vec3(0, .7125f, 0),
          "Ground yaw should survive the fall gate and decay after updating angular velocity");
    rider.controls.steering = 0;
    rider.step();
    check(rider.body.angular_momentum == vec3(0), "Releasing steering failed to remove the decayed target");

    Rider air;
    air.inputs.airborne = true;
    air.controls.state = 6;
    air.controls.first_offset = .125f;
    air.controls.second_offset = -.125f;
    air.inputs.pitch = .5f;
    air.controls.steering = .5f;
    air.step();
    check(air.body.angular_momentum == vec3(0), "Enabled air steering without Cant");
    air.inputs.cant = true;
    air.step();
    check(air.body.angular_momentum == vec3(-1, .25f, 0) * .9954f,
          "Wrong air scaling, pitch axis, or state-six offset blend");
    air.controls.falling = true;
    air.step();
    check(air.body.angular_momentum == vec3(0), "Kept air control while falling");
}

void impact_reaction() {
    Rider rider;
    auto limits = tuning;
    limits.tumble_impulse_limit = 60;
    limits.fall_impulse_limit = 120;
    check(!rate_ride_impact({0, 1, 0}, limits, rider.controls, false, 12),
          "A hit on the tumble threshold should leave the rider upright");
    const auto vertical = rate_ride_impact({0, 2, 0}, limits, rider.controls, true, 12);
    check(vertical && vertical->direction == 3 && vertical->recovery_state == 1 && !rider.controls.falling,
          "Vertical hits count toward impact strength but zero lateral speed uses the nonpositive X branch");
    check(!rate_ride_impact({0, 3, 0}, limits, rider.controls, false, 2) && !rider.controls.falling,
          "A stronger hit replaced an already queued tumble");
    const auto reaction = rate_ride_impact({.25f, 0, -.25f}, tuning, rider.controls, true, 12);
    check(reaction && reaction->recovery_state == 1 && reaction->direction == 3 && !rider.controls.falling,
          "Tumble should break axis ties toward X, account for stance and leave the rider upright");
    rider.controls.state = 10;
    check(!rate_ride_impact({0, 0, .25f}, tuning, rider.controls, false, 12),
          "Tumbled during a push");
    const auto fall = rate_ride_impact({0, 0, 1}, tuning, rider.controls, false, 12);
    check(fall && fall->direction == 1 && rider.controls.falling, "Failed to interrupt push with a fall");
    check(!rate_ride_impact({1, 0, 0}, tuning, rider.controls, false, 12), "Requeued an existing fall");
}

void rock() {
    Rider rider;
    rider.body.momentum.z = 64;
    rider.velocity.linear.z = 8;
    rider.inputs.player_fall = .8f;
    rider.inputs.speed = 8;
    check(!rider.step() && rider.body.momentum.z == 64, "Rock hazard includes the material threshold");
    rider.inputs.player_fall += 1e-10;
    rider.inputs.speed = 6;
    check(!rider.step() && rider.body.momentum.z == 64, "Rock hazard includes the speed threshold");
    rider.inputs.speed = 8;
    auto pending = rider;
    pending.inputs.pending_state = 2;
    check(!pending.step() && !pending.controls.falling && pending.body.momentum.z == 32,
          "A queued reaction suppresses another reaction, not the impact itself");
    const auto result = rider.step();
    check(result && result->recovery_state == 11 && result->direction == 0 && rider.controls.falling &&
          rider.body.momentum.z == 32 && rider.velocity.linear.z == 4 && rider.body.angular_momentum.x < -15,
          "Rock impact lost the lever arm, direction or immediate fall flag");
    check(!rider.step() && rider.body.momentum.z == 32, "Applied the hazard twice after a fall");
}
} // namespace

int main() {
    try { push(); rival_brake(); speed_compensation(); halfpipe(); steering(); impact_reaction(); rock(); }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
