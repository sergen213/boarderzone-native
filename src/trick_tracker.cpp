#include "trick_tracker.hpp"
#include "ride_forces.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace boarder {
namespace {
constexpr float tick = .01f;

// G 100aa630 compares the rider's local down axis against a double.
bool head_down(const RideBasis& rotation) {
    return rotation[4] < -.173;
}

// G 100aa389: horizontal travel direction, then the Y component of
// (-reference) cross travel. Only the launch angle uses this reference.
float launch_angle(const RideBasis& rotation, float forward_speed, glm::vec3 reference) {
    const float x = rotation[2], z = rotation[8];
    const float xx = x * x;
    if (double(z) * z + xx <= std::numeric_limits<float>::epsilon()) return 0;
    const double scale = ride_inverse_root(xx + z * z);
    const float travel_x = float(x * scale), travel_z = float(z * scale);
    const float sine = float(double(reference.x) * travel_z - double(reference.z) * travel_x);
    return float(std::asin(std::clamp(double(forward_speed < 0 ? -sine : sine), -1., 1.)));
}

// G 100ab4d0: the required parity selects which whole turns to count.
int half_turns(float angle, bool odd, bool reversed) {
    constexpr float turns_per_radian = .15915493667125702f;
    const double turns = std::abs(double(angle)) * turns_per_radian;
    const int count = odd ? 2 * int(turns) + 1 : 2 * int(turns + .5);
    return (angle > 0) == reversed ? count : -count;
}
} // namespace

void TrickTracker::clear() {
    hits_.clear();
    speech_.clear();
}

void TrickTracker::begin_tick(const TrickJudge& judge, int gesture, bool goofy) {
    speech_.clear();
    gesture_ = gesture;
    goofy_ = goofy;
    max_height_ = judge.max_height;
    height_offset_ = judge.height_offset;
    height_max_points_ = judge.height_max_points;
}

void TrickTracker::finish(const TrickJudge& judge, const TrickScore& score) {
    caption_.clear(); // G 10085527 calls 100aa240 before either verdict, even a silent one.
    auto verdict = score_speech(judge, score);
    if (verdict.clear) speech_.push_back(std::move(verdict));
}

void TrickTracker::takeoff(int side, bool reversed, const RideBasis& rotation, float flip,
                           float forward_speed, glm::vec3 reference) {
    if (landing_age_ < 0) return;
    hits_.emplace_back().side = side;
    caption_.clear(); // G 100aa530: a new hit replaces the previous readout.
    landing_age_ = -1;
    flight_ = {};
    flight_.angle = launch_angle(rotation, forward_speed, reference);
    flight_.reversed = reversed;
    flight_.forward = forward_speed > 0;
    flight_.description.flip_started = std::abs(flip) > .15f;
    flight_.negative_flip = flight_.description.flip_started && (flip < 0) == reversed;
    flight_.head_down = head_down(rotation);
    speech_.push_back({"jumping", {}, false, true}); // G 100aa54e: only if idle.
}

void TrickTracker::air(float clearance, const RideBasis& rotation, bool grabbing, glm::vec3 angular) {
    if (hits_.empty()) return;
    if (landing_age_ >= 0) {
        landing_age_ += tick;
        // G 100aa81d: even a late fall counts from landing, not the fall.
        if (landing_age_ >= 5.f && !caption_.empty()) caption_.clear();
        return;
    }

    auto& hit = hits_.back();
    ++hit.samples;
    hit.height = std::max(hit.height, clearance);
    // G 100aa69e: only a different nonempty name starts a new segment.
    if (gesture_ && gesture_ != flight_.gesture) {
        flight_.gesture = gesture_;
        flight_.held = 0;
    }
    // G 100aa761: score the same retained name used for the caption.
    // Physics-only callers can report a grab without identifying the gesture.
    if (flight_.gesture || grabbing || flight_.grab_samples) ++flight_.grab_samples;
    if (flight_.gesture && ++flight_.held > flight_.longest) {
        flight_.longest = flight_.held;
        flight_.description.gesture = flight_.gesture; // G 100abdab: first wins ties.
    }
    const bool inverted = head_down(rotation);
    if (inverted && !flight_.head_down) ++flight_.inversions;
    flight_.head_down = inverted;
    const double spin = double(rotation[7]) * angular.z + double(rotation[4]) * angular.y +
                        double(rotation[1]) * angular.x;
    flight_.angle = float(flight_.angle + spin * tick);
    flight_.seconds += tick;
}

void TrickTracker::landing(float alignment) {
    if (hits_.empty() || flight_.seconds < .5f || landing_age_ >= 0) return;
    landing_age_ = 0;
    auto& hit = hits_.back();
    hit.landing = std::abs(alignment);
    hit.fakie = flight_.forward != (alignment > 0);
    hit.flips = flight_.negative_flip ? -flight_.inversions : flight_.inversions;
    hit.grab_ratio = float(double(flight_.grab_samples) / hit.samples);
    const bool pipe = hit.side != 0;
    hit.half_turns = half_turns(flight_.angle, pipe != hit.fakie, flight_.reversed);
    if (pipe && hit.half_turns != 0) {
        const bool negative_alley = hit.side == 1 ? flight_.reversed : !flight_.reversed;
        hit.alley_oop = (hit.half_turns < 0) == negative_alley;
    }
    if (!hit.fell) {
        // G 100aa909 compares the launch direction to the rider's stance at contact.
        flight_.description.switched = flight_.reversed != goofy_;
        // G 100ab000 uses amplitude before any subsequent fall penalty.
        const double height = double(hit.height) + height_offset_;
        const double amplitude = pipe ? std::clamp(height / max_height_, 0., 1.) * height_max_points_ : 0.;
        speech_.push_back(landing_speech(hit, flight_.description, amplitude, &caption_));
    }
}

void TrickTracker::fall() {
    if (hits_.empty()) return;
    auto& hit = hits_.back();
    if (!hit.fell && landing_age_ < (hit.side == 0 ? 5.f : 2.f)) {
        hit.fell = true;
        caption_ = "FALL!"; // G 100ac587
        speech_.push_back({"falling", {}, true}); // G 100ac4ae: once per hit.
    }
}
} // namespace boarder
