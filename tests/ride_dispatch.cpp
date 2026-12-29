#include "ride_dispatch.hpp"
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;

void check(bool ok, const char* message) { if (!ok) throw std::logic_error(message); }

struct Rider {
    RideDispatch control;
    RideDispatchTuning tuning{3, .5f, 1.3f, 8, 2.5f, .3f};
    DownhillSettings settings{{50, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, {2, 10, .5f}}, {}, {}, {}, {}};
    DownhillState downhill{};
    RideInputState keys;

    Rider() {
        settings.impulse.start_push_speed_limit = 9.7f;
        settings.finish.jump = {.4f, .85f, .04f, 250};
        downhill.body.rotation = {1, 0, 0, 0, 1, 0, 0, 0, 1};
        downhill.motion.no_contact = false;
    }
    auto step(int animation, bool ready = false) {
        return dispatch_ride(control, tuning, settings, downhill, keys, animation, ready);
    }
};

void rider_contact() {
    Rider rider;
    auto& state = rider.downhill;
    auto& control = rider.control;
    rider.settings.impulse.tumble_impulse_limit = 80;
    rider.settings.impulse.fall_impulse_limit = 120;
    state.body.inverse_mass = 1.f / rider.settings.forces.mass;
    state.body.rotation = {0, 0, 1, 0, 1, 0, -1, 0, 0};
    control.hit_by_rider(state, rider.settings, {50, 0, 0});
    check(state.velocity.linear == glm::vec3(1, 0, 0) && state.motion.published_velocity == glm::vec3(0) &&
          state.body.angular_momentum == glm::vec3(0), "Hit doubled momentum, spun rider or changed pair snapshot");
    check(!control.falling && control.pending_state == 2 && control.direction == 1 && control.recovery_state == 1,
          "Fall threshold equality should queue a longitudinal tumble");
    control.hit_by_rider(state, rider.settings, {0, 0, 100});
    check(state.body.momentum == glm::vec3(50, 0, 100) && !control.falling && control.direction == 1,
          "Second contact lost momentum or overwrote the first tumble");
    control.reset(true);
    control.hit_by_rider(state, rider.settings, {51, 0, 0});
    check(control.falling && control.direction == 0 && control.recovery_state == 11 && rider.step(1).state == 2,
          "Reversed rider hit failed to start a fall on the next dispatch");
}

void push() {
    Rider rider;
    rider.keys.poll({false, false, true, false, false, false, false});
    rider.downhill.motion.no_contact = true;
    check(rider.step(1).state == 1, "Pushed in air");
    rider.downhill.motion.no_contact = false;
    check(rider.step(10).state == 1, "Pushed before ride animation returned");
    check(rider.step(1).state == 10 && rider.control.state_seconds == 0, "Push did not start on touchdown");
    for (int i = 0; i < 51; ++i) check(rider.step(10).state == 10, "Early push release");
    check(rider.step(1).state == 10, "Push released without matching animation");
    const auto frame = rider.step(10);
    check(frame.entry_state == 10 && frame.state == 1 && frame.state_seconds > .5f &&
          rider.control.state_seconds == 0 && rider.control.previous_state == 10,
          "Lost release impulse timer on return to riding");
}

void jump() {
    Rider rider;
    rider.keys.poll({false, true, true, false, false, false, true});
    check(rider.step(1).state == 3, "Push won over jump");
    for (int i = 0; i < 20; ++i) rider.step(1);
    check(rider.control.charge.load_time == 0 && rider.control.first_offset == 0, "Charged while animation lagged");
    for (int i = 0; i < 8; ++i) rider.step(3);
    rider.keys.poll({false, true, true, false, false, false, false});
    const auto release = rider.step(3);
    check(release.state == 5 && release.jump.moving && !release.jump.pulse && release.jump.spin > .08f &&
          release.jump.flip == -release.jump.spin && release.pitch == 1, "Wrong charge axis or release tick");
    rider.downhill.motion.no_contact = true;
    for (int i = 0; i < 3; ++i) {
        const auto frame = rider.step(3);
        check(frame.state == 5 && frame.jump.moving && !frame.jump.pulse, "Animation delay interrupted movement");
    }
    const auto pulse = rider.step(5);
    check(pulse.state == 6 && pulse.jump.moving && pulse.jump.pulse == .4635294f, "Lost pulse on air transition");
    rider.keys.poll({true, false, false, false, false, true, true});
    check(!rider.step(5).jump.moving && rider.control.trick == 13, "Repeated pulse or wrong air gesture");
    const auto landing = rider.step(6);
    check(landing.state == 8 && landing.damp_rotation, "Break trick failed");
    rider.downhill.body.angular_momentum = {10, -10, 0};
    break_ride_trick(rider.downhill.body, rider.tuning);
    check(rider.downhill.body.angular_momentum == glm::vec3(3, -3, 0), "Trick break did not damp rotation");
    rider.downhill.motion.no_contact = false;
    rider.step(8);
    rider.step(1);
    rider.keys.poll({false, true, false, false, false, false, false});
    const auto tap = rider.step(3);
    check(tap.state == 4 && tap.jump.moving && !tap.first_offset && !tap.second_offset, "Tap reused charge or spin");
    check(rider.step(4).state == 1, "Grounded tap stuck");
    rider.step(1);
    rider.step(1);
    check(rider.step(1).jump.pulse == .7f, "Ride state erased an outstanding tap");
}

void tap_landing() {
    Rider rider;
    rider.control.reversed = true;
    rider.keys.poll({.right = true, .forward = true, .jump = true});
    rider.step(1);
    for (int i = 0; i < 7; ++i) rider.step(3);
    check(rider.control.first_offset > 0 && rider.control.second_offset == rider.control.first_offset,
          "Reversed stance did not reflect the flip charge");

    // The release is the eighth addition of .01f, still below .08f.
    rider.keys.jump = false;
    const auto tap = rider.step(3);
    check(tap.state == 4 && tap.pitch == -1 && !tap.jump.spin && !tap.jump.flip,
          "Last short tap retained a charged rotation");
    rider.downhill.motion.no_contact = true;
    rider.downhill.motion.clearance = rider.tuning.on_air_height_limit;
    rider.keys.steering = -.15f;
    check(rider.step(4).state == 4, "Tap ended at the steering or height threshold");
    rider.downhill.motion.clearance = 4;
    rider.keys.steering = -.16f;
    check(rider.step(4).state == 8, "High flight took priority over a steered tap landing");
}

void trick_priority() {
    Rider rider;
    rider.control.state = 5;
    rider.control.reversed = true;
    rider.downhill.motion.no_contact = true;
    rider.keys.poll({.left = true, .right = true, .forward = true, .backward = true, .trick = true, .jump = true});
    check(rider.step(5).state == 6 && rider.control.trick == 14,
          "Opposing keys did not select the left-back trick independently of stance");
    const auto held = rider.keys;
    rider.keys = held.finish_turn();
    check(rider.step(6).state == 6 && rider.control.trick == 6,
          "Finish turn lost the raw gesture or allowed a modifier or jump break");
    rider.keys = held;
    const auto landing = rider.step(6, true);
    check(landing.state == 8 && !landing.damp_rotation, "Jump broke a trick already ready to land");
}

void charge_over_drop() {
    Rider rider;
    rider.keys.jump = true;
    rider.step(1);
    rider.downhill.motion.no_contact = true;
    rider.downhill.motion.clearance = 1.4f;
    for (int i = 0; i < 36; ++i)
        check(rider.step(3).state == 3, "Lost jump at clearance equality");
    rider.downhill.motion.clearance = 2;
    rider.downhill.motion.no_contact = false;
    rider.step(3);
    rider.downhill.motion.no_contact = true;
    for (int i = 0; i < 35; ++i)
        check(rider.step(3).state == 3, "Recontact didn't clear the charge air timer");
    const auto drop = rider.step(3);
    check(drop.state == 7 && !drop.jump.moving && !drop.jump.pulse, "Airborne hold released a jump");
}

void stance_and_tumble() {
    Rider rider;
    rider.control.stance_seconds = rider.tuning.stance_min_change_time;
    rider.downhill.motion.published_velocity.z = -.5f;
    check(rider.step(1).state == 1, "Switched stance on speed equality");
    rider.downhill.motion.published_velocity.z = -1;
    rider.keys.poll({false, false, true, false, false, false, false});
    const auto turn = rider.step(1);
    check(turn.state == 9 && turn.reversed && turn.pitch == -1, "Stance change did not precede push and pitch");
    DownhillResult hit{};
    hit.reaction = RockReaction{1, 3};
    rider.control.accept(hit);
    check(rider.step(1).state == 9 && rider.step(9).state == 1 && rider.step(9).pending_state == 2,
          "Tumble interrupted stance change");
    const auto tumble = rider.step(1);
    check(tumble.entry_state == 2 && tumble.state == 2 && tumble.pending_state == 12 && !tumble.falling &&
          rider.control.direction == 3, "Tumble not delivered after stance change");
    check(rider.step(2).state == 1 && rider.control.direction == 4, "Tumble failed to recover");
}

void fall_and_reset() {
    Rider rider;
    rider.control.reversed = true;
    DownhillResult hit{};
    hit.falling = true;
    hit.reaction = RockReaction{11, 2};
    rider.control.accept(hit);
    const auto tumble = rider.step(1);
    check(tumble.state == 2 && tumble.falling && rider.step(2).state == 11, "Skipped impact before fall");
    rider.step(2);
    rider.downhill.motion.speed = 8;
    rider.step(11);
    check(!rider.control.fall_seconds, "Started fall clock before animation sync or on speed equality");
    rider.downhill.motion.speed = 2;
    for (int i = 0; i < 248; ++i) check(!rider.step(11).reset_requested, "Early fall reset");
    rider.downhill.motion.speed = 10;
    const auto reset = rider.step(11);
    check(reset.reset_requested && reset.state == 1 && !reset.falling && reset.reversed &&
          rider.control.previous_state == 11 && !rider.control.state_seconds && !rider.control.fall_seconds,
          "Fall clock stopped at speed or reset lost stance");
    hit.reaction = RockReaction{1, 0};
    hit.response.started_fall = true;
    rider.control.accept(hit);
    check(rider.step(1).state == 11, "Upper-body fall did not replace queued minor tumble");
}

void rival_warp_stance() {
    Rider rider;
    rider.control.reversed = true;
    rider.keys.longitudinal = 1;
    check(rider.step(1).pitch == -1, "Warp fixture did not begin in reversed stance");
    rider.control.reset(false);
    rider.downhill.motion.no_contact = true;
    const auto first = rider.step(1);
    check(!first.reversed && first.pitch == 1, "Rival warp reversed or discarded the held pilot pitch");
}

void charge_limits() {
    Rider rider;
    rider.keys.jump = true;
    rider.step(1);
    rider.keys.joystick = true;
    rider.keys.horizontal = rider.keys.longitudinal = 1.02f;
    rider.control.first_offset = .995f;
    rider.control.second_offset = -.995f;
    auto frame = rider.step(3);
    check(frame.first_offset == 1 && frame.second_offset == -1, "Charge axes exceeded the spin and flip limits");
    rider.keys.horizontal = -.25f;
    rider.keys.longitudinal = .2f;
    frame = rider.step(3);
    check(frame.first_offset == 1 - .011f && frame.second_offset == 0,
          "Reversal snapped or the inclusive neutral threshold kept charging");
    rider.control.reset(rider.control.reversed);
    check(rider.control.first_offset == frame.first_offset && !rider.step(3).first_offset,
          "Recovery should retain the charge until entry to riding, even before animation sync");
}

void joystick_charge() {
    Rider rider;
    rider.keys.poll({.jump = true, .stick = StickAxes{-8192, -32768}});
    rider.step(1);
    const auto load = rider.step(3);
    check(load.first_offset == -.011f && load.second_offset == -.011f, "Joystick rate or stance");
    for (int i = 0; i < 32; ++i) rider.step(3);
    check(rider.control.first_offset == -.3125f, "Charge overshot partial stick input");
    rider.keys.poll({.jump = true, .stick = StickAxes{-4096, 0}});
    check(rider.step(3).first_offset == 0, "Low deflection did not reset charge");
    rider.control.state = 6;
    rider.downhill.motion.no_contact = true;
    rider.keys.poll({.cant = true, .stick = StickAxes{24576, -4096}});
    rider.step(6);
    check(rider.control.trick == 9, "Shallow diagonal should select the east trick");
    rider.keys.poll({.stick = StickAxes{24576, -16384}});
    rider.step(6);
    check(rider.control.trick == 2, "Diagonal trick sector or latched button");
    rider.keys.poll({.stick = StickAxes{2048, 1024}});
    rider.step(6);
    check(rider.control.trick == 0, "Center drift triggered an air trick");

    // G 10097132 subtracts a float turn. The first sample is just past
    // 22.5 degrees but still in sector 1; one more stick unit crosses it.
    rider.keys.poll({.stick = StickAxes{8913, -3692}});
    rider.step(6);
    check(rider.control.trick == 1, "Rounded the east sector boundary inward");
    rider.keys.poll({.stick = StickAxes{8913, -3693}});
    rider.step(6);
    check(rider.control.trick == 2, "Missed the first diagonal sample");
}

void mouse_charge() {
    Rider rider;
    rider.keys.poll({.jump = true, .mouse = MouseAxes{640, 409}});
    rider.step(1);
    const auto load = rider.step(3);
    check(load.first_offset == .01f && load.second_offset == -.01f && load.pitch == 103 / 512.f,
          "Mouse charge used joystick rate, filtered steering or reversed pitch");
    for (int i = 0; i < 25; ++i) rider.step(3);
    check(rider.control.first_offset == .25f && rider.control.second_offset == -103 / 512.f,
          "Charge overshot partial mouse deflection");
    rider.keys.poll({.jump = true, .mouse = MouseAxes{614, 410}});
    const auto neutral = rider.step(3);
    check(!neutral.first_offset && !neutral.second_offset && neutral.pitch == 102 / 512.f,
          "Mouse charge dead zone erased pitch or kept a spin");

    rider.control.state = 5;
    rider.keys.poll({.mouse = MouseAxes{584, 440}});
    rider.step(5);
    check(!rider.control.trick, "Mouse diagonal inside the radial dead zone started a trick");
    rider.keys.poll({.mouse = MouseAxes{585, 440}});
    rider.step(5);
    check(rider.control.trick == 2, "Mouse trick incorrectly required a full axis or a charge");
    rider.control.state = 6;
    rider.keys.poll({.mouse = MouseAxes{768, 406}});
    rider.step(6);
    check(rider.control.trick == 1, "Shallow mouse diagonal missed the east sector");
    rider.keys.poll({.mouse = MouseAxes{768, 405}});
    rider.step(6);
    check(rider.control.trick == 2, "Mouse missed the first diagonal sample past 22.5 degrees");
}

void flight() {
    Rider rider;
    rider.downhill.motion.no_contact = true;
    rider.downhill.motion.clearance = 3;
    check(rider.step(1).state == 1, "Natural air at threshold");
    rider.downhill.motion.clearance = 4;
    check(rider.step(1).state == 7 && rider.step(1, true).state == 7 && rider.step(7, true).state == 8,
          "Natural air ignored animation or landing prediction");
    check(rider.step(8).state == 8, "Landing ended without contact");
    rider.downhill.motion.no_contact = false;
    check(rider.step(8).state == 1, "Landing did not return to riding");

    rider.control.state = 8;
    rider.control.stance_seconds = rider.tuning.stance_min_change_time;
    rider.downhill.motion.published_velocity.z = -.5001f;
    rider.downhill.velocity.linear.z = -.5f;
    check(rider.step(8).state == 9 && rider.control.reversed, "Braking masked a landing stance change");
}
} // namespace

int main() {
    try {
        push(); jump(); tap_landing(); trick_priority(); charge_over_drop();
        stance_and_tumble(); fall_and_reset(); rival_warp_stance(); charge_limits();
        joystick_charge(); mouse_charge(); flight(); rider_contact();
    }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
