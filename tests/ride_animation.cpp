#include "ride_animation.hpp"
#include "downhill.hpp"
#include "installation.hpp"
#include "rider_config.hpp"
#include <cmath>
#include <cstdlib>
#include <fstream>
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

void configured_response_curves() {
    struct Fixture {
        std::filesystem::path root;
        Fixture() {
            auto pattern = (std::filesystem::temp_directory_path() / "boarder-ride-animation-XXXXXX").string();
            if (!mkdtemp(pattern.data())) throw std::runtime_error("Cannot create animation fixture");
            root = pattern;
        }
        ~Fixture() { std::error_code error; std::filesystem::remove_all(root, error); }
        void save(const char* key, std::string_view settings) const {
            std::ofstream file(root / key);
            file.exceptions(std::ios::failbit | std::ios::badbit);
            file << settings;
        }
    } fixture;
    std::filesystem::create_directories(fixture.root / "data/characters");
    fixture.save("data/characters/player_types.txt",
                 R"(player { player_config_file="rider.txt"; bone_config_file="bones.txt"; };)");
    fixture.save("rider.txt", "mass=50;");
    fixture.save("bones.txt", "sequence_data {};");
    fixture.save("data/characters/plrgencnf.txt", "canting_damp_off_speed=0;");
    fixture.save("data/characters/morph_cnf.txt", R"(
        turn_morphing_speed=1; down_turn_morphing_speed=1; down_trans_speed=.5;
        fall_trans_speed=.5; fall_sub_trans_speed=.5;
        fall_air_blend_start_height=4; fall_air_blend_end_height=2;
    )");
    const Installation game(fixture.root);
    Rider r{RideAnimator(RiderConfig(game, "rider.txt"))};

    // Both G editions select unit damping at equality (1008aa38–52,
    // 1008b023–38); even stationary steering retains its full range.
    r.input.steering = -1;
    check(r.tick(1).pose.first.first.phase == 1, "Zero cant threshold damped stationary riding");
    for (int i = 0; i < 4; ++i) r.tick(3);
    check(r.tick(3).pose.first.first.phase == 1, "Zero cant threshold damped stationary crouching");

    // G 10089bcf–10089bfa passes the heights in file-field order to the
    // signed ramp (US 100d2f00 / EU 100d2e60). G 1008a2d4–1008a30b
    // approaches the clamped value by .1 during the impact-to-roll blend.
    r.animator.reset();
    r.ride.motion.clearance = 3;
    for (int i = 0; i < 4; ++i) r.tick(11);
    const auto start = r.tick(11).pose.second;
    check(start.first.index == 17 && start.second.index == 18 && start.second_weight == .5f,
          "Descending fall heights did not seed the roll pair at the midpoint");
    r.ride.motion.clearance = 5;
    check(close(r.tick(11).pose.second.second_weight, .4f), "High clearance did not reduce the air roll weight");
    r.ride.motion.clearance = 1;
    check(close(r.tick(11).pose.second.second_weight, .5f), "Low clearance did not restore the air roll weight");
}

void response_curves() {
    // The tilt line stores 1/6 as a float but computes -10/6 before
    // rounding the slope. Using the stored slope for both changes the pose.
    constexpr AnimationRamp tilt(10, 0, 16, 1);
    check(tilt(13) == .5 + 7 * 0x1p-26, "Tilt intercept used the rounded slope");
    constexpr AnimationRamp sensitivity(6, 1, 30, .25f);
    check(sensitivity(0) == 1 && sensitivity(18) == .625 && sensitivity(40) == .25,
          "Descending steering sensitivity did not clamp by output value");
}

void reset_primes_riding() {
    Rider r;
    for (int i = 0; i < 4; ++i) r.tick(10);

    const auto check_reset = [&](bool reversed, float steering, float speed, float phase, float tilt) {
        r.ride.motion.speed = speed;
        r.animator.reset(reversed, r.ride, steering);
        const auto& frame = r.animator.current();
        check(r.animator.state() == 1 && r.animator.allows_foot_probes() && frame.flip_output_z == reversed,
              "Placement did not replace the old animation with the new riding stance");
        check(frame.pose.first.first.index == 0 && frame.pose.second.first.index == 1 &&
              frame.pose.first.first.phase == phase && frame.pose.second.first.phase == phase &&
              frame.pose.second_weight == tilt, "Placement must apply exactly one unsquatted turn and tilt update");
    };

    check_reset(false, 1, 16, .375f, .5f);
    r.input.steering = 1;
    const auto& continued = r.tick(1).pose;
    check(continued.first.first.index == 1 && continued.first.first.phase == .25f,
          "The first movement did not continue from the primed frame");

    check_reset(false, -1, 16, .625f, .5f);
    check_reset(true, .25f, 5, .5625f, 0);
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

void grab_reselection() {
    // Alpine Medium Replay_3 samples 9288–9296 (both editions): a new
    // request starts releasing trick0, then trick0 is requested again.
    auto rates = tuning();
    rates.trick = .015f;
    rates.transition[6] = .08f;
    rates.break_points[0] = .55f;
    Rider r{RideAnimator(rates)};
    r.input.trick = 1;
    r.tick(6);
    for (int i = 0; i < 13 + 37; ++i) r.tick(6);

    r.input.trick = 2;
    r.tick(6);
    r.input.trick = 1;
    for (int i = 0; i < 29; ++i) r.tick(6);
    const auto release = r.tick(6).pose.first;
    check(release.first.index == 28 && release.first.phase == 0x1.fffff2p-1f && release.second_weight == 0,
          "Reselecting the grab interrupted its forward release");

    const auto change = r.tick(6).pose.first;
    check(change.first.index == 28 && change.first.phase == 1.f && change.second.index == 28 &&
          change.second.phase == 0.f && change.second_weight == .16f,
          "Reselecting the same grab collapsed its two endpoint poses");
    for (int i = 0; i < 5; ++i) r.tick(6);
    const auto endpoint = r.tick(6).pose.first;
    check(endpoint.first.phase == 1.f && endpoint.second.phase == 0.f && endpoint.second_weight == 1.f,
          "Reselecting the grab skipped its final blend before restarting");
    const auto restarted = r.tick(6).pose.first;
    check(restarted.first.index == 28 && restarted.first.phase == .015f && restarted.second_weight == 0,
          "Reselecting the grab did not restart its hold clock");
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

void airborne_stance_and_finish() {
    // Alpine Ramp Easy guide 1442–1444, both editions: still airborne,
    // 15 at .980000317 -> 15 at 1 -> flipped riding at .508000016.
    // G 1008a8d0/1008a8f0 gate departure, 1008d789–1008d7a4 adopts
    // the flip before riding updates. At finish, G 100855cf–dc selects
    // steer -1 instead of the device axis without forcing a pose label.
    auto rates = tuning();
    rates.stance = .035f;
    rates.turn = .016f;
    rates.tilt = .032f;
    rates.transition[9] = double(.035f) * 1.45f;
    for (float steering : {1.f, -1.f}) {
        Rider r{RideAnimator(rates)};
        r.ride.motion.no_contact = true;
        r.ride.motion.speed = 16;
        r.tick(9);
        for (int i = 0; i < 20; ++i) r.tick(9);
        for (int i = 0; i < 27; ++i) r.tick(9);
        const auto before = r.tick(9);
        check(!before.flip_output_z && before.pose.first.first.index == 15 &&
              before.pose.first.first.phase == .9800003170967102f, "Airborne stance lost its authored clock");
        r.input.reversed = true;
        r.input.steering = steering;
        const auto boundary = r.tick(1);
        check(!boundary.flip_output_z && boundary.pose.first.first.phase == 1,
              "Stance published the mirrored pose before the handoff");
        const auto after = r.tick(1);
        check(after.flip_output_z && after.pose.first.first.index == 0 && after.pose.second_weight == .032f &&
              after.pose.first.first.phase == (steering > 0 ? .5080000162124634f : .492f),
              "Riding did not use the new stance when applying the effective turn");
    }
}

void crash_handoffs() {
    auto rates = tuning();
    rates.tumble = .013f;
    rates.transition[1] = .035f;
    Rider stumble{RideAnimator(rates)};
    stumble.input.tumble = 2;
    for (int i = 0; i < 4; ++i) stumble.tick(2);
    for (int i = 0; i < 58; ++i) stumble.tick(1);
    const auto start = stumble.tick(1).pose;
    const auto next = stumble.tick(1).pose;
    // Alpine Medium Replay_0 samples 6466–6468 (both): directional
    // tumble freezes at 1 while riding enters at neutral .5, weights
    // 0, .035, .07. G 10089ee0/10089f00 gate the outgoing clip.
    check(start.first.first.index == 25 && start.first.first.phase == 1 &&
          start.second.first.index == 0 && start.second.first.phase == .5f && start.second_weight == 0 &&
          next.first.first.phase == 1 && next.second_weight == .035f,
          "Stumble interrupted its final phase or skipped the neutral crossfade");

    // Alpine Hard Replay_2 samples 8697–8698 and 8744–8745 (both):
    // .974999726 impact-to-ground weight, then .015 grounded phase;
    // later the .704999566 back pose gives way to the primed rider.
    // G 1008a0dc–1008a109 commits above one; the grounded clock starts
    // on that same tick at 1008a3f5–1008a40b. G 1008dc40 / 1008d670
    // clear and prime the pose on relocation, not via a get-up clip.
    rates.fall_switch = .065f;
    rates.ground = .015f;
    Rider crash{RideAnimator(rates)};
    crash.ride.body.rotation = {0, 1, 0, -1, 0, 0, 0, 0, 1};
    crash.ride.velocity.angular.z = .5f;
    crash.result.response.both_corrected = true;
    for (int i = 0; i < 4; ++i) crash.tick(11);
    for (int i = 0; i < 25; ++i) crash.tick(11);
    const auto impact = crash.tick(11).pose;
    check(impact.first.first.index == 21 && impact.second.first.index == 19 &&
          impact.second_weight == .974999725818634f, "Hard impact committed before the last blend sample");
    const auto grounded = crash.tick(11).pose;
    check(grounded.first.first.index == 19 && grounded.first.second.index == 20 &&
          grounded.first.first.phase == .015f && grounded.first.second_weight == 1 && grounded.second_weight == 0,
          "Grounded back pose did not start on the commit tick");
    for (int i = 0; i < 46; ++i) crash.tick(11);
    check(crash.animator.current().pose.first.first.phase == .704999566078186f, "Grounded clock lost its authored phase");
    crash.animator.reset();
    const auto recovered = crash.tick(1).pose;
    check(recovered.first.first.index == 0 && recovered.first.first.phase == .5f &&
          recovered.first.second_weight == .48000001907348633f && recovered.second_weight == 0,
          "Recovery carried the hard-fall pose into the first riding update");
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
    configured_response_curves();
    reset_primes_riding();
    start_push();
    foot_probe_handoff();
    stance_handoff();
    empty_pose_slots();
    squat();
    phase_precision();
    ollie_release();
    jump();
    grab_reselection();
    release_boundaries();
    airborne_stance_and_finish();
    crash_handoffs();
    tumble_and_fall();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
