#include "ride_animation.hpp"
#include "downhill.hpp"
#include "ride_approach.hpp"
#include "rider_config.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace boarder {
namespace {
// G 10089ae6..10089cd6: these are the state table slots, not SKL ordinals.
enum Label { riding = 1, tumbling, crouching, ollie, pushing, grabbing, airborne, landing, stance, starting, fallen };
using Pair = ReplayBlend<ReplayClip>;

RidePoseTuning read_tuning(const RiderConfig& config) {
    const auto& general = config.general;
    const auto& game = config.game;
    const auto morph = read_settings(game.require("data/characters/morph_cnf.txt"));
    // G 1008f4d0 registers the rate for each clip separately. A missing
    // transition does not inherit the default riding transition.
    const auto rate = [&](std::string_view key, float initial) { return rider_number(morph, key, initial); };
    const auto normal = rate("default_trans_speed", .02f);
    RidePoseTuning tuning{
        config.mass, rider_number(general, "canting_damp_off_speed", 10),
        rider_number(general, "landing_h_offset", .8f), rider_number(general, "landing_h_scale", .3f),
        rate("down_morphing_speed", .035f), rate("turn_morphing_speed", .02f), rate("tilt_morphing_speed", .02f),
        rate("down_turn_morphing_speed", .02f), rider_number(general, "stance_simple_ms", .035f),
        rate("start_push_morphing_speed", .013f), rate("push_morphing_speed", .002f),
        rate("push_spin_morphing_speed", .095f), rate("ollie_morphing_speed", .018f),
        rate("trick_morphing_speed", .03f), rate("on_air_morphing_speed", .06f),
        rate("landing_morphing_speed", .04f), rate("landing_turn_morphing_speed", .04f),
        rate("landing_to_norm_direction_factor", .5f), rate("tumble_morphing_speed", .013f),
        rate("tumble_start_index_temp", .25f), rate("fall_sub_trans_speed", .04f),
        rate("fall_roll_morphing_speed", .01f), rate("fall_ground_morphing_speed", .02f),
        rate("fall_falling_morphing_speed", .009f), rate("fall_air_blend_start_height", 1),
        rate("fall_air_blend_end_height", 3),
        {0, normal, rate("tumble_trans_speed", .08f), rate("down_trans_speed", .075f),
         rate("ollie_trans_speed", .3f), rate("push_trans_speed", .02f), rate("trick_trans_speed", .0625f),
         rate("on_air_trans_speed", .065f), rate("landing_trans_speed", .04f),
         // G 1008a9f5 returns the product in ST(0). The first float store
         // is after adding the previous weight at 1008d826–1008d82c.
         double(normal) * 1.45f, rate("start_push_trans_speed", .05f), rate("fall_trans_speed", .07f)}, {}};
    // G 1008aa29/1008b013 only divide below the cant threshold, so zero
    // disables speed damping. G 10089bfa constructs a signed height ramp.
    if (tuning.air_end == tuning.air_start)
        throw std::runtime_error("Fall blend heights must differ");

    const auto players = read_settings(game.require("data/characters/player_types.txt"));
    const auto entry = std::ranges::find_if(players, [&](const Setting& item) {
        return item.name == "player" && resource_key(text(item.children, "player_config_file")) == config.character;
    });
    if (entry == players.end()) throw std::runtime_error("Unknown player configuration: " + config.character);
    const auto sequences = rider_sequences(read_settings(game.require(text(entry->children, "bone_config_file"))));
    for (unsigned i = 0; i < tuning.break_points.size(); ++i) {
        const auto handle = ReplayClip{28 + i, 0}.handle();
        const auto sequence = sequences.find(handle);
        if (sequence == sequences.end()) continue;
        const float point = sequence->second.break_point;
        if (point < 0 || point > 1) throw std::runtime_error("Invalid trick break point: " + std::string(handle));
        tuning.break_points[i] = point;
    }
    return tuning;
}

Pair mix(unsigned first, unsigned second, float phase, float weight) {
    return {{first, phase}, {second, phase}, weight};
}


// G 1008b5ea and 1008b87e compare before spilling the subtraction.
// Rounding the threshold to float can reverse a grab or delay landing.
bool past_release_point(float phase, float target) {
    return phase > double(target) - .004f;
}

// Riding stores the damped axis at G 1008aa6f. Crouching instead
// keeps it through the phase remap and stores only at 1008b0a3.
double turn(const RidePoseInput& input, float speed, float limit) {
    const auto axis = input.reversed ? -input.steering : input.steering;
    return speed < limit ? double(speed) / limit * axis : axis;
}

double forward_spin(const DownhillState& ride) {
    const auto& axis = ride.body.rotation;
    const auto& spin = ride.velocity.angular;
    return double(axis[8]) * spin.z + double(axis[5]) * spin.y + double(axis[2]) * spin.x;
}
} // namespace

RideAnimator::RideAnimator(const RiderConfig& config) : RideAnimator(read_tuning(config)) {}
RideAnimator::RideAnimator(const RidePoseTuning& tuning)
    : rates_(tuning), fall_air_(tuning.air_start, 0, tuning.air_end, 1) {
    reset();
}

void RideAnimator::reset(bool reversed) {
    prime_normal(reversed, 0, 0, 0);
}

void RideAnimator::reset(bool reversed, const DownhillState& ride, float steering) {
    prime_normal(reversed, steering, ride.motion.speed, ride.motion.support_force);
}

void RideAnimator::prime_normal(bool reversed, float steering, float speed, float support_force) {
    // G 1008d670 enters riding and runs one normal update before the
    // controller ticks: current launch speed and held steering, no squat.
    active_ = riding;
    foot_probes_ = true;
    destination_ = 0;
    leaving_ = false;
    normal_ = {};
    frame_ = {};
    frame_.flip_output_z = reversed;
    RidePoseInput input{};
    input.state = riding;
    input.steering = steering;
    input.reversed = reversed;
    normal(input, speed, support_force);
}

void RideAnimator::enter(int label, const RidePoseInput& input, const DownhillState& ride) {
    phase_ = 0;
    leaving_ = false;
    switch (label) {
    case riding:
        normal_ = {};
        if (input.previous_state == landing && input.state == riding)
            normal_.turn = (input.reversed ? -input.steering : input.steering) * rates_.landing_direction;
        break;
    case tumbling:
        // G 1008a020 also maps the cleared direction (4) to clip 27.
        if (input.tumble < 0 || input.tumble > 4) throw std::runtime_error("Invalid tumble direction");
        clip_ = 23 + input.tumble;
        phase_ = rates_.tumble_start;
        break;
    case crouching: clip_ = 2; phase_ = .5f; break;
    case ollie: clip_ = 10; break;
    case pushing:
        // G 1008b280. Ties above the dead zone select the spin, not the flip.
        if (std::abs(input.spin) < .05f && std::abs(input.flip) < .05f) clip_ = 5;
        else if (std::abs(input.flip) > std::abs(input.spin)) clip_ = input.flip > 0 ? 6 : 7;
        else clip_ = (input.reversed ? -input.spin : input.spin) > 0 ? 8 : 9;
        break;
    case grabbing: trick_ = {Trick::hold, input.trick}; break;
    case airborne: clip_ = 14; break;
    case landing: landing_ = {}; break;
    case stance: clip_ = 15; break;
    case starting: clip_ = 16; break;
    case fallen:
        fall_ = {};
        fall_.air = float(fall_air_(ride.motion.clearance));
        fall_.face = fall_.face_target = forward_spin(ride) > 0 ? 0.f : 1.f;
        break;
    }
}

RideAnimator::Pair RideAnimator::Fall::pair(Mode which) const {
    if (which == roll) return mix(17, 18, roll_phase, air);
    if (which == ground) return mix(19, 20, ground_phase, back);
    return mix(21, 22, falling_phase, face);
}

RideAnimator::Pair RideAnimator::pair(int label) const {
    switch (label) {
    case riding: return mix(0, 2, .5f - normal_.turn * .5f, .5f);
    case grabbing:
        if (trick_.stage == Trick::change)
            return {{27u + trick_.previous, 1}, {27u + trick_.current, 0}, phase_};
        return mix(27u + trick_.current, 27u + trick_.current, phase_, 0);
    case landing:
        return landing_.turn < 0 ? mix(12, 11, phase_, landing_.turn + 1) : mix(11, 13, phase_, landing_.turn);
    case fallen: return fall_.pair(fall_.mode);
    default: return mix(clip_, clip_, phase_, 0);
    }
}

// G 1008aa10: turn samples all four clips at a common phase. The two
// independent weights are posture (down) and tilt, continuing into squat.
bool RideAnimator::normal(const RidePoseInput& input, float speed, float support_force) {
    constexpr AnimationRamp down(8.3f, 0, 27.8f, .6f), sensitivity(6, 1, 30, .25f), tilt(10, 0, 16, 1);
    auto& n = normal_;
    // G 1008aad7 reloads sensitivity from a float; 1008ab37 keeps the
    // posture ramp in the register until after combining it with pressure.
    constexpr float retention = .99f;
    const double load = double(support_force) / rates_.mass * 1.3f * float(sensitivity(speed));
    n.load = std::clamp(float(double(n.load) * retention + load * (1 - retention)), 0.f, 1.f);
    const double pressure = n.load > .3f ? n.load : 0;
    const float posture = float(pressure + down(speed) * (1 - pressure));
    approach(n.turn, leaving_ ? 0 : float(turn(input, speed, rates_.cant_damp_speed)), rates_.turn);
    const float target = leaving_ ? (n.tilt > 1.5f ? 2 : n.tilt > .5f ? 1 : 0) : input.squatting ? 2 : float(tilt(speed));
    approach(n.tilt, target, leaving_ ? rates_.tilt * 1.5f : rates_.tilt);
    approach(n.down, leaving_ ? .5f : posture, leaving_ ? rates_.down * 3 : rates_.down);

    const float t = .5f - n.turn * .5f;
    if (n.tilt < 1) {
        const float weight = n.tilt < .004f ? 0 : n.tilt > .996f ? 1 : n.tilt;
        frame_.pose = {mix(0, 2, t, n.down), mix(1, 3, t, n.down), weight};
    } else {
        const bool squat = n.tilt - 1 > .996f;
        const float weight = squat ? 0 : n.down;
        frame_.pose = {mix(1, 3, t, weight), mix(4, 4, t, weight), squat ? 1 : n.tilt - 1};
    }
    return leaving_ && (n.tilt < .004f || (n.tilt > .996f && n.tilt < 1.004f) || n.tilt > 1.996f);
}

// G 1008b380. Releasing early retraces the motion; at the break point the
// old trick finishes forward. A separate pair blend then changes clips.
void RideAnimator::trick(int requested) {
    auto& t = trick_;
    if (t.stage == Trick::change) {
        approach(phase_, 1, float(rates_.transition[grabbing] * 2));
        frame_.pose.first = pair(grabbing);
        if (phase_ > .996f) {
            t.stage = Trick::hold;
            phase_ = 0;
        }
    } else if (t.stage == Trick::release) {
        approach(phase_, t.end, rates_.trick);
        frame_.pose.first = pair(grabbing);
        if (phase_ > .996f || phase_ < .004f) {
            t.previous = t.current;
            t.current = requested;
            t.stage = Trick::change;
            phase_ = 0;
        }
    } else {
        if (t.current == 0 && phase_ > .996f) phase_ = 0;
        // G 1008b507 looks up the active grab, not every possible trick.
        float point = 1;
        if (t.current) {
            const auto& configured = rates_.break_points.at(t.current - 1);
            if (!configured) throw std::runtime_error("Missing animation handle: trick" + std::to_string(t.current - 1));
            point = *configured;
        }
        approach(phase_, point, rates_.trick);
        frame_.pose.first = pair(grabbing);
        if (requested != t.current) {
            t.stage = Trick::release;
            t.end = past_release_point(phase_, point) ? 1.f : 0.f;
        }
    }
}

// G 1008a0a0. The fall controller crossfades its own pairs while the outer
// label remains 11; it cannot hand off until this internal blend completes.
void RideAnimator::fall(const DownhillState& ride, const DownhillResult& result) {
    auto& f = fall_;
    const float clearance = ride.motion.clearance;
    const float spin = float(forward_spin(ride));
    const float back = ride.body.rotation[3] < 0 ? 1.f : 0.f;
    if (f.mode != f.target) {
        const bool impact = f.mode == Fall::falling || f.target == Fall::falling;
        const double next = f.blend + double(rates_.fall_switch) * (impact ? .6f : 1.f);
        f.blend = float(next);
        if (next > 1) f.mode = f.target;
    } else {
        if (f.mode != Fall::roll && (clearance > 1 || (!ride.motion.no_contact && !result.response.board_corrected &&
                                                      result.contact.maximum_clearance > .4f))) {
            f.target = Fall::roll;
        } else if (f.mode == Fall::roll && spin < std::numbers::pi_v<float> / 2 && result.response.board_corrected) {
            f.target = Fall::falling;
            f.face = f.face_target = spin > 0 ? 0.f : 1.f;
        } else if (f.mode != Fall::ground && result.response.both_corrected && spin < std::numbers::pi_v<float> / 5) {
            f.target = Fall::ground;
            f.back = back;
        }
        if (f.mode != f.target) f.blend = 0;
    }
    const double next = double(f.roll_phase) + rates_.roll;
    f.roll_phase = next > 1 ? 0 : float(next);
    approach(f.air, float(fall_air_(clearance)), .1f);
    if (f.mode != f.target) {
        frame_.pose = {f.pair(f.mode), f.pair(f.target), f.blend};
        f.ground_phase = f.falling_phase = 0;
        return;
    }
    if (f.mode == Fall::ground) {
        approach(f.ground_phase, 1, rates_.ground);
        approach(f.back, back, rates_.fall_switch);
    } else if (f.mode == Fall::falling) {
        const float target = 1 - result.contact.maximum_clearance;
        if (target > f.falling_phase) approach(f.falling_phase, target, rates_.falling);
        // G 1016a978 compares against a double product of two binary32 values.
        if (std::abs(spin) > double(std::numbers::pi_v<float>) * .2f) f.face_target = spin > 0 ? 0.f : 1.f;
        approach(f.face, f.face_target, rates_.fall_switch);
    }
    frame_.pose.first = f.pair(f.mode);
}

bool RideAnimator::advance(const RidePoseInput& input, const DownhillState& ride, const DownhillResult& result) {
    auto& pose = frame_.pose;
    pose.second_weight = 0;
    bool ready = leaving_;
    switch (active_) {
    case riding: return normal(input, ride.motion.speed, ride.motion.support_force);
    case crouching:
        approach(phase_, leaving_ ? .5f : float(.5 - .5 * turn(input, ride.motion.speed, rates_.cant_damp_speed)),
                 rates_.down_turn);
        ready = leaving_ && phase_ > .496f && phase_ < .504f;
        break;
    case grabbing: trick(input.trick); return leaving_;
    case airborne: approach(phase_, 1, rates_.air); break;
    case fallen:
        fall(ride, result);
        return leaving_ && fall_.mode == fall_.target;
    case landing: {
        auto& l = landing_;
        // Only a current departure request can latch the fall, even
        // though readiness remembers earlier requests (G 1008b8bd).
        if (input.state != active_ && input.falling) l.falling = true;
        if (!l.touched) {
            // G 1008b8e7–1008b904 stores only after the full height remap.
            const double height = double(ride.motion.clearance) - rates_.landing_height;
            l.target = std::clamp(float(1 - height * rates_.landing_scale), 0.f, 1.f);
        }
        l.touched |= !ride.motion.no_contact;
        approach(phase_, l.target, rates_.landing);
        approach(l.turn, input.reversed ? -input.steering : input.steering, rates_.landing_turn);
        ready = leaving_ && l.touched && (l.falling || past_release_point(phase_, l.target));
        break;
    }
    case ollie: approach(phase_, 1, rates_.ollie); ready = leaving_ && phase_ > .6f; break;
    case pushing: approach(phase_, 1, clip_ >= 8 ? rates_.push_spin : rates_.push); break;
    case stance: approach(phase_, 1, rates_.stance); break;
    case starting: approach(phase_, 1, rates_.start_push); break;
    case tumbling: approach(phase_, 1, rates_.tumble); break;
    }
    pose.first = pair(active_);
    if (active_ == starting || active_ == tumbling || active_ == stance || active_ == pushing)
        return leaving_ && phase_ > .996f;
    return ready;
}

const ReplayAnimation& RideAnimator::step(RidePoseInput input, const DownhillState& ride, const DownhillResult& result) {
    // G 10084b97 -> 1008d770. Both endpoints freeze during a handoff. Write
    // the old weight before advancing it; strict > 1 publishes the new label.
    // Morph_State +1c defaults to false (10089eb0). Only these three
    // states override it. During a blend the destination owns the query
    // even while state() still reports the outgoing pose.
    const auto pose = destination_ ? destination_ : active_;
    foot_probes_ = pose == riding || pose == crouching || pose == stance;
    if (destination_ && active_ == stance) {
        active_ = destination_;
        destination_ = 0;
        frame_.flip_output_z = input.reversed;
    }
    if (destination_) {
        frame_.pose = {outgoing_, pair(destination_), blend_};
        const double next = blend_ + rates_.transition[destination_];
        blend_ = float(next);
        if (next > 1) {
            active_ = destination_;
            destination_ = 0;
        }
        return frame_;
    }
    // G 10089a59 clears thirteen slots. Slots 0 and 12 stay empty, so
    // 1008d874 selects riding without changing the controller's own label.
    if (input.state < 0 || input.state > 12 || input.trick < 0 || input.trick > 16)
        throw std::runtime_error("Unknown ride animation state or trick");
    const int requested = input.state == 0 || input.state == 12 ? riding : input.state;
    leaving_ |= requested != active_;
    // State updates use the animation's flip; new-state setup reads the
    // control object's stance, which may already have changed.
    const bool reversed = input.reversed;
    input.reversed = frame_.flip_output_z;
    if (advance(input, ride, result)) {
        input.reversed = reversed;
        if (requested != active_) {
            outgoing_ = active_ == riding ? (normal_.tilt > 1 ? frame_.pose.second : frame_.pose.first) : pair(active_);
            destination_ = requested;
            blend_ = 0;
        }
        enter(requested, input, ride);
    }
    return frame_;
}
} // namespace boarder
