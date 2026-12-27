#include "ride_animation.hpp"
#include "downhill.hpp"
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;
void check(bool ok, const char* message) { if (!ok) throw std::logic_error(message); }
bool close(float a, float b) { return std::abs(a - b) < 1e-6f; }

RidePoseTuning tuning() {
    RidePoseTuning t{};
    t.mass = 50;
    t.cant_damp_speed = 10;
    t.down = .01f;
    t.turn = .25f;
    t.tilt = .5f;
    t.start_push = .25f;
    t.push = .125f;
    t.push_spin = .5f;
    t.trick = .125f;
    t.break_points[0] = .25f;
    t.break_points[1] = .75f;
    t.tumble = .25f;
    t.tumble_start = .25f;
    t.fall_switch = .5f;
    t.roll = .125f;
    t.air_start = 1;
    t.air_end = 3;
    t.transition.fill(.5f);
    return t;
}

struct Rider {
    RideAnimator animator{tuning()};
    RidePoseInput input{};
    DownhillState ride{};
    DownhillResult result{};
    const ReplayAnimation& tick(int state) {
        input.state = state;
        return animator.step(input, ride, result);
    }
};

void response_curves() {
    // The tilt line stores 1/6 as a float but computes -10/6 before
    // rounding the slope. Using the stored slope for both changes the pose.
    constexpr AnimationRamp tilt(10, 0, 16, 1);
    check(tilt(13) == .5 + 7 * 0x1p-26, "Tilt intercept used the rounded slope");
    constexpr AnimationRamp sensitivity(6, 1, 30, .25f);
    check(sensitivity(0) == 1 && sensitivity(18) == .625 && sensitivity(40) == .25,
          "Descending steering sensitivity did not clamp by output value");
}

void start_push() {
    Rider r;
    r.ride.motion.speed = 5;
    r.input.steering = 1;
    const auto start = r.tick(1).pose;
    check(start.first.first.phase == .375f && start.first.first.index == 0 && start.first.second.index == 2,
          "Normal steering must advance by the turn rate, not jump to the target");
    r.tick(10);
    const auto blend = r.tick(10).pose;
    check(blend.first.first.phase == .5f && blend.second.first.handle() == "start_push" && blend.second_weight == 0,
          "Start push did not freeze the outgoing steering pose at the beginning of the blend");
    check(r.tick(1).pose.second_weight == .5f && r.animator.state() == 1, "Transition finished at equality");
    check(r.tick(1).pose.second_weight == 1 && r.animator.state() == 10, "A control change cancelled the animation handoff");
    for (int i = 1; i <= 4; ++i) {
        const auto& pose = r.tick(1).pose;
        check(pose.first.first.index == 16 && pose.first.first.phase == .25f * i && pose.second_weight == 0,
              "Start push did not finish after an early release");
    }
    check(r.tick(1).pose.second.first.index == 0 && r.animator.state() == 10, "Missed return to normal stance");
    r.animator.reset(true);
    r.input.steering = .25f;
    const auto& reverse = r.tick(1);
    check(reverse.flip_output_z && reverse.pose.first.first.phase == .5625f, "Reverse stance failed to mirror damped steering");
}

void foot_probe_handoff() {
    for (int label = 2; label <= 11; ++label) {
        Rider r;
        r.input.tumble = 1;
        r.tick(label);
        check(r.animator.allows_foot_probes(), "A request changed the probes before its first blend tick");
        r.tick(label);
        check(r.animator.state() == 1 && r.animator.allows_foot_probes() == (label == 3 || label == 9),
              "The outgoing riding pose overrode the destination's foot probes");
    }
}

void stance_handoff() {
    auto rates = tuning();
    rates.stance = .996f;
    Rider r{RideAnimator(rates)};
    for (int i = 0; i < 4; ++i) r.tick(9);
    r.input.reversed = true;
    r.input.steering = 1;
    r.ride.motion.speed = 10;
    const auto& boundary = r.tick(1);
    check(!boundary.flip_output_z && boundary.pose.first.first.index == 15 &&
          boundary.pose.first.first.phase == .996f, "Stance flipped before finishing its clip");
    check(r.tick(1).pose.first.first.phase == 1 && r.animator.state() == 9,
          "Stance released at equality instead of strictly above the threshold");
    const auto& turn = r.tick(1);
    check(turn.flip_output_z && turn.pose.first.first.index == 0 && turn.pose.first.first.phase == .625f &&
          r.animator.state() == 1, "Leaving stance did not immediately steer with the new foot forward");
}

void empty_pose_slots() {
    auto rates = tuning();
    rates.landing = 1;
    rates.landing_direction = .5f;
    for (int slot : {0, 12}) {
        Rider r{RideAnimator(rates)};
        for (int i = 0; i < 4; ++i) r.tick(8);
        r.ride.motion.no_contact = false;
        r.input.previous_state = 8;
        r.input.steering = 1;
        r.tick(slot);
        const auto& destination = r.tick(slot).pose.second.first;
        check(destination.index == 0 && destination.phase == .5f,
              "An empty pose slot must return to riding without inheriting landing steering");
        r.tick(slot);
        r.tick(slot);
        check(r.animator.state() == 1, "An empty slot became the active animation");
    }
}

void squat() {
    Rider r;
    r.input.squatting = true;
    r.ride.motion.speed = 16;
    const auto a = r.tick(1).pose;
    check(a.second.first.index == 1 && a.second.second.index == 3 && a.second_weight == .5f,
          "Squat must pass through the tilted turn clips");
    r.tick(1);
    const auto b = r.tick(1).pose;
    check(b.first.first.index == 1 && b.second.first.index == 4 && b.second_weight == .5f,
          "Second half of squat must blend tilted motion into crouch");
    const auto& c = r.tick(1).pose;
    check(c.second_weight == 1 && c.second.second_weight == 0, "Full squat retained a partial turn blend");
}

void phase_precision() {
    auto rates = tuning();
    rates.down_turn = rates.landing = 1;
    rates.landing_height = 1;
    rates.landing_scale = .4f;

    Rider crouch{RideAnimator(rates)};
    crouch.ride.motion.speed = 6;
    crouch.input.steering = 1;
    for (int i = 0; i < 4; ++i) crouch.tick(3);
    check(crouch.tick(3).pose.first.first.phase == .2f,
          "Crouch steering lost precision below the damping limit");

    Rider landing{RideAnimator(rates)};
    landing.ride.motion.no_contact = true;
    landing.ride.motion.clearance = 2.75f;
    for (int i = 0; i < 4; ++i) landing.tick(8);
    check(landing.tick(8).pose.first.first.phase == .299999982f,
          "Landing pose rounded the scaled clearance before subtraction");
}

void ollie_release() {
    auto rates = tuning();
    rates.ollie = .6f;
    rates.air = .125f;
    Rider r{RideAnimator(rates)};
    for (int i = 0; i < 4; ++i) r.tick(4);
    r.tick(7);
    check(r.tick(7).pose.first.first.phase == 1, "Ollie released at the exact .6 threshold");
    const auto& blend = r.tick(7).pose;
    check(blend.first.first.index == 10 && blend.second.first.index == 14 && blend.second.first.phase == 0,
          "Ollie did not blend to the start of the airborne pose");
    r.tick(7);
    r.tick(7);
    r.tick(8);
    const auto& landing = r.tick(8).pose;
    check(landing.first.first.phase == .125f && landing.second.first.index == 11,
          "Airborne pose waited for the end of the clip before landing");
}

void jump() {
    Rider r;
    r.input.spin = r.input.flip = .05f;
    for (int i = 0; i < 4; ++i) r.tick(5);
    const auto takeoff = r.tick(6).pose.first.first;
    check(takeoff.handle() == "bs_spin_push" && takeoff.phase == .5f,
          "Spin did not win the dead-zone tie or use its separate push clock");
    r.input.trick = 1;
    for (int i = 0; i < 4; ++i) r.tick(6);
    for (int i = 0; i < 5; ++i) r.tick(6);
    const auto hold = r.animator.current().pose.first.first;
    check(hold.handle() == "trick0" && hold.phase == .25f, "Grab passed its rig break point");
    r.input.trick = 2;
    r.tick(6);
    for (int i = 0; i < 6; ++i) r.tick(6);
    const auto& change = r.tick(6).pose.first;
    check(change.first.index == 28 && change.first.phase == 1 && change.second.index == 29 && change.second.phase == 0 &&
          change.second_weight == 1, "Changing a held trick did not preserve the endpoint phases");
}

void release_boundaries() {
    auto rates = tuning();
    rates.trick = .123f;
    rates.landing_height = 1;
    rates.landing_scale = .4f;
    rates.landing = .015f;

    // Two .123 steps reach the float just above the unrounded .25 - .004.
    // One step earlier must still retract the same grab.
    for (bool early : {false, true}) {
        Rider grab{RideAnimator(rates)};
        grab.input.trick = 1;
        for (int i = 0; i < 4; ++i) grab.tick(6);
        if (!early) grab.tick(6);
        grab.input.trick = 2;
        grab.tick(6);
        check(grab.tick(6).pose.first.first.phase == (early ? 0.f : .36900001764297485f),
              "Grab released in the wrong direction at the rig break point");
    }

    Rider landing{RideAnimator(rates)};
    landing.ride.motion.clearance = 3.115f;
    landing.ride.motion.no_contact = true;
    for (int i = 0; i < 4 + 8; ++i) landing.tick(8);
    landing.ride.motion.no_contact = false;
    landing.tick(8);
    landing.tick(1);
    const auto& handoff = landing.tick(1).pose;
    check(handoff.first.first.phase == .14999999105930328f && handoff.second.first.index == 0 &&
          handoff.second_weight == 0, "Landing rounded its exit threshold and delayed the handoff");

    rates.landing = .125f;
    Rider canceled{RideAnimator(rates)};
    canceled.ride.motion.no_contact = true;
    for (int i = 0; i < 4; ++i) canceled.tick(8);
    canceled.tick(1);
    canceled.ride.motion.no_contact = false;
    canceled.input.falling = true;
    canceled.tick(8);
    check(canceled.tick(11).pose.first.first.phase == .375f,
          "A canceled departure latched a later fall and restarted landing");
    check(canceled.tick(11).pose.second.first.index == 21,
          "An active fall did not release the grounded landing");
}

void tumble_and_fall() {
    Rider r;
    r.input.tumble = 3;
    for (int i = 0; i < 4; ++i) r.tick(2);
    const auto tumble = r.tick(11).pose.first.first;
    check(tumble.handle() == "tumble_right" && tumble.phase == .5f, "Lost the direction or configured tumble entry phase");
    for (int i = 0; i < 5; ++i) r.tick(11);
    r.ride.motion.clearance = 3;
    r.tick(11);
    const auto& blend = r.tick(1).pose;
    check(blend.first.first.index == 21 && blend.second.first.index == 17 && close(blend.second_weight, .3f) &&
          close(blend.second.second_weight, .2f), "Fall rotation and altitude weights were not independent");
    r.tick(1);
    r.tick(1);
    check(r.animator.state() == 11 && close(r.animator.current().pose.second_weight, .9f),
          "Return to riding interrupted the internal fall transition");
    const auto& roll = r.tick(1).pose;
    check(roll.first.first.index == 17 && roll.first.first.phase == .625f && roll.second_weight == 0,
          "Roll cycle did not run through the internal fall transition");
}
} // namespace

int main() try {
    response_curves();
    start_push();
    foot_probe_handoff();
    stance_handoff();
    empty_pose_slots();
    squat();
    phase_precision();
    ollie_release();
    jump();
    release_boundaries();
    tumble_and_fall();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
