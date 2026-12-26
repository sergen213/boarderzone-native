#include "rival_pilot.hpp"
#include "career.hpp"
#include "ride_forces.hpp"
#include "rider_config.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace boarder {
namespace {
glm::dvec3 xz(const TrackPoint& point) { return {point.x, 0, point.z}; }
glm::dvec3 xz(glm::vec3 point) { return {point.x, 0, point.z}; }
double squared(glm::dvec3 v) { return glm::dot(v, v); }

double path_bend(glm::dvec3 ab, glm::dvec3 bc, double ab_squared) {
    // G 1012b935..ba41: the norms use the original coordinates, but
    // the directions use float deltas. Only the final Z stays unrounded.
    const double incoming = 1 / std::sqrt(ab_squared + .001);
    const double outgoing = 1 / std::sqrt(squared(bc) + .001);
    const float ax = float(float(ab.x) * incoming), az = float(float(ab.z) * incoming);
    const float bx = float(float(bc.x) * outgoing);
    const double bz = float(bc.z) * outgoing;
    return 1 - (bz * az + double(bx) * ax);
}
} // namespace

RivalPilot::RivalPilot(const Installation& game, std::string_view config, unsigned route)
    : path_(read_trajectory_data(game.require(course_content_directory(resource_key(config)) +
                                                "AI_Paths/AI_Path_" + std::to_string(route) + ".dat"))) {
    if (path_.tags.size() < 3 || !std::ranges::all_of(path_.parameters, [](float v) { return std::isfinite(v); }))
        throw std::runtime_error("Invalid AI route " + std::to_string(route));
    const auto settings = read_settings(game.require("Data/Characters/ai_steering_tweak_config.txt"));
    evasion_ = {number(settings, "ai_evasion_range_sq"), number(settings, "ai_evasion_short_sq"),
                number(settings, "ai_evasion_too_short_sq"), number(settings, "ai_evasion_curve_modifier"),
                number(settings, "ai_evasion_factor")};
    speed_fudge_ = number(settings, "ai_speed_fudge_factor");
    max_bend_ = number(settings, "ai_squat_max_path_bend");
    small_deviation_ = number(settings, "small_deviation_compensation");
    large_deviation_ = number(settings, "large_deviation_compensation");
    slant_ = number(settings, "surface_slant_compensation");
    jump_init_ = initial_jump_fraction(read_settings(game.require("Data/Characters/plrgencnf.txt")));
    if (jump_init_ == 1) throw std::runtime_error("Invalid AI jump magnitude range");
    restart();
}

std::size_t RivalPilot::next_jump(std::size_t from) const {
    while (from < path_.tags.size() && path_.tags[from] != 2) ++from;
    return from;
}

void RivalPilot::restart() {
    // G 1012b032, b0b3..b119, b208: only the duplicate branch bypasses +5.
    cursor_ = squared(xz(path_.points[2]) - xz(path_.points[1])) < 1e-6f ? 2 : 6;
    jump_ = next_jump(0);
    command_ = {};
    stalls_ = cooldown_ = blink_phase_ = 0;
    trick_chosen_ = simplify_next_ = false;
    learned_ = {path_.points.size(), 0, 0};
}

float RivalPilot::parameter(std::size_t index) const {
    if (index == learned_.first) return learned_.here;
    if (index == learned_.first + 1) return learned_.next;
    return path_.parameters[index];
}

void RivalPilot::recover(const HeightField& terrain, glm::vec3 position) {
    // G 1012c36d..382: compare the XZ norm before rounding the new best.
    const auto& points = path_.points;
    const auto rider = xz(position);
    std::size_t nearest = 0;
    float best = float(squared(xz(points[0]) - rider));
    for (std::size_t i = 1; i < points.size(); ++i) {
        const double distance = squared(xz(points[i]) - rider);
        if (distance < best) { best = float(distance); nearest = i; }
    }
    // G 1012c411..441, c514: advance even when too close to the end to warp.
    cursor_ = std::max(cursor_, nearest) + 1;
    while (cursor_ < points.size() && path_.tags[cursor_] == 3) ++cursor_;
    if (cursor_ >= points.size() || nearest + 4 > points.size()) return;
    const auto& point = points[cursor_];
    // G 1012c641..68c: aim from the spawn, but search from nearest + 2,
    // even when that point lies behind the new cursor.
    for (std::size_t i = nearest + 2; i < points.size(); ++i) {
        if (points[i].x == point.x && points[i].z == point.z) continue;
        const auto direction = xz(points[i]) - xz(point);
        const float height = float(ride_surface_height(terrain, point.x, point.z) + 2);
        command_.teleport = RideSpawn{{point.x, height, point.z}, glm::vec3(direction)};
        cooldown_ = 500;
        return;
    }
}

float RivalPilot::steer(const HeightField& terrain, const RivalFrame& rider, glm::vec3 aim, glm::vec3 offset) {
    // G 1012b66b: while charging, sight along the path rather than back
    // towards it. The lateral correction still uses the original offset.
    if (command_.keys.jump) aim -= offset;
    const auto right = xz(rider.right);
    const auto normal = ride_surface_normal(terrain, rider.position.x, rider.position.z);
    const float length_sq = float(squared(aim));
    const double sine = length_sq > 0 ? glm::dot(right, glm::dvec3(aim)) * ride_inverse_root(length_sq) : 0;
    float angle = float(std::asin(std::clamp(sine, -1., 1.)));
    float slope = float(-glm::dot(right, xz(normal)));
    const double lateral = glm::dot(right, glm::dvec3(offset));
    float sign = lateral < 0 ? -1.f : 1.f;
    if (rider.reversed) { angle = -angle; slope = -slope; sign = -sign; }
    angle = float(angle + double(slant_) * slope);

    // G 1012b846..b8ee uses the absolute projection, not distance to the line.
    const double d = std::abs(lateral);
    if (d > 1 && cursor_ > 10) {
        simplify_next_ = d < 2;
        return angle + sign * large_deviation_;
    }
    simplify_next_ = rider.state != 2;
    return float(angle + sign * small_deviation_ * (d > .5 ? 1. : d * .2));
}

bool RecoveryView::protects(glm::vec3 rider) const {
    // G 1012a380 measures from the observer, not the human.
    return float(squared(glm::dvec3(rider) - glm::dvec3(eye))) <= 900 && in_cone(rider);
}

bool RecoveryView::shows_rival(glm::vec3 rider) const {
    // G 10129f38..62: the 120 m visibility limit is independent of the
    // shorter solid-contact and recovery ranges.
    return float(squared(glm::dvec3(rider) - glm::dvec3(eye))) <= 14400 && in_cone(rider);
}

bool RecoveryView::in_cone(glm::vec3 rider, float radius) const {
    // G 10014d10 moves the apex back by the observed model's radius.
    // G 10010854–1001086b: reciprocal corner Z and its squared cosine.
    // These are the observed original values, independent of presentation FOV.
    constexpr float inverse_cosine = 1.60078096f, cosine_squared = .390243918f;
    const double shift = double(radius) * inverse_cosine;
    // G 10014d5c..4dbb keeps the vertical apex through subtraction
    // and the relative Z through projection, but not through the norm.
    const float x = rider.x - (eye.x - float(forward.x * shift));
    const float y = float(rider.y - (eye.y - forward.y * shift));
    const double z = double(rider.z) - (eye.z - float(forward.z * shift));
    const double along = z * forward.z + double(y) * forward.y + double(x) * forward.x;
    const float projected = float(along);
    if (along < 0 || projected > shift + depth + radius) return false;
    const double distance_sq = double(float(z)) * float(z) + double(y) * y + double(x) * x;
    return double(projected) * projected > distance_sq * cosine_squared;
}

RivalCommand RivalPilot::drive(const HeightField& terrain, const RivalFrame& rider,
                               std::span<const RivalFrame> others, const RecoveryView& view, std::uint32_t& seed) {
    auto& keys = command_.keys;
    command_.teleport.reset();
    command_.brake = 0;
    // G 10129efc..9ff3 reads the *previous* steering decision before
    // dispatching input. Always keep solids within 5 m, or 80 m in view.
    const float distance_sq = float(squared(glm::dvec3(rider.position) - glm::dvec3(view.eye)));
    command_.simplify = simplify_next_ && distance_sq >= 25 &&
                        (distance_sq >= 6400 || !view.in_cone(rider.position));
    if (cooldown_) blink_phase_ = (blink_phase_ + 1) % 25;
    command_.blink_hidden = cooldown_ && blink_phase_ < 13;
    if (rider.terminal) {
        // G 100855cf and 1012b3cd: finish-turn latch, no new steering draws.
        keys = keys.finish_turn();
        return command_;
    }
    const auto& points = path_.points;
    if (cursor_ + 3 >= points.size()) {
        keys.steering = 0; // G 1012b419: coast, not a finish event.
        return command_;
    }
    if (cooldown_) --cooldown_;
    const auto i = cursor_;
    const auto a = xz(points[i]), b = xz(points[i + 1]), c = xz(points[i + 2]);
    const auto ab = b - a, bc = c - b;
    // G 1012b4dd compares the norm before rounding it for division.
    const double ab_squared = squared(ab);
    if (ab_squared < 1e-6f) {
        ++cursor_;
        keys.steering = 0;
        return command_;
    }
    const auto p = xz(rider.position);
    const double t = glm::dot(p - a, ab) / float(ab_squared);
    if (t > 1) {
        ++cursor_;
        stalls_ = 0;
    } else if (++stalls_ > 200 && cursor_ > 15 && !view.protects(rider.position)) {
        // G 1012b7db: the timer is not a stall gate.
        recover(terrain, rider.position);
        stalls_ = 0;
        return command_;
    }

    if (rider.state == 6 || rider.state == 7) {
        if (!trick_chosen_) {
            // G 1012bc77: both switches fall through to +1, but their
            // draws precede the random trick bit in the shared stream.
            career_random(seed);
            career_random(seed);
            keys.horizontal = keys.longitudinal = 1;
            keys.trick = (career_random(seed) & 1) != 0;
            trick_chosen_ = true;
        }
        return command_;
    }
    trick_chosen_ = keys.trick = false;
    keys.horizontal = keys.longitudinal = 0;
    const glm::vec3 position(p);
    float steering = steer(terrain, rider, glm::vec3(b + t * bc) - position, glm::vec3(a + t * ab) - position);
    const auto& tags = path_.tags;
    if (tags[i] == 3 || tags[i + 1] == 3 || tags[i + 2] == 3) simplify_next_ = false;
    if (!others.empty() && others.size() < 15)
        steering = evade_rivals(rider, others, steering, evasion_, simplify_next_);
    else
        steering = std::clamp(steering, -1.f, 1.f);

    // Input +05 requests a start push; +04 requests a squat. KeyboardState
    // names those bytes crouch and push respectively.
    const float speed = rider.speed, limit = parameter(i + 1);
    keys.crouch = speed < 10 && std::abs(steering) < .3;
    keys.push = std::abs(steering) < .2 && (limit < 10 || limit >= speed) &&
                path_bend(ab, bc, ab_squared) < max_bend_;
    if (tags[i] == 1 && !keys.jump) {
        // G 1012ba87: read A/B from before the crossing, but write the
        // learned speeds at the already advanced cursor and its successor.
        if (limit < 10 && tags[i + 1] != 2) {
            learned_ = {cursor_, float((1. + speed_fudge_) * speed), speed * 2};
        } else if (speed > 5 && speed > parameter(i)) {
            command_.brake = (speed - parameter(i)) * .5f;
            if (std::abs(steering) > .25) steering = std::copysign(.99f, steering);
        }
    }

    // G 1012bb5a: compare squared distance to a speed-scaled threshold.
    // Advance the jump marker only after passing it, not on the release tick.
    keys.jump = false;
    if (jump_ < points.size()) {
        const double threshold = (double(parameter(jump_)) - jump_init_) / (1. - jump_init_) * speed * 4;
        keys.jump = cursor_ < jump_ && float(squared(xz(points[jump_]) - p)) < threshold;
        if (cursor_ > jump_) jump_ = next_jump(jump_ + 1);
    }
    keys.steering = steering;
    return command_;
}
} // namespace boarder
