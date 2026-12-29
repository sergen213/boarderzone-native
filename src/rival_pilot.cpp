#include "rival_pilot.hpp"
#include "career.hpp"
#include "ride_forces.hpp"
#include "rider_config.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace boarder {
namespace {
glm::dvec3 xz(const TrackPoint& point) { return {point.x, 0, point.z}; }
glm::dvec3 xz(glm::vec3 point) { return {point.x, 0, point.z}; }
double squared(glm::dvec3 v) {
    // HTL 100054a0: add Z and Y before X. At the observer range
    // boundaries this can change which float the pilot stores.
    return (v.z * v.z + v.y * v.y) + v.x * v.x;
}

bool visible_rival(const RecoveryView& view, glm::vec3 rider, float distance_sq) {
    // G 10129f38..62: independent of the shorter contact and recovery ranges.
    return distance_sq <= 14400 && view.in_cone(rider);
}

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

RivalPath::RivalPath(const Installation& game, std::string_view config, unsigned route, PathStatistics initial)
    : number(route), track(read_ai_path(game.require(course_content_directory(resource_key(config)) +
                                                    "AI_Paths/AI_Path_" + std::to_string(route) + ".dat"))),
      initial_(initial) {
    if (track.tags.size() < 3 || !std::ranges::all_of(track.parameters, [](float v) { return std::isfinite(v); }))
        throw std::runtime_error("Invalid AI route " + std::to_string(route));
    restart();
}

void RivalPath::restart() {
    parameters = track.parameters;
    statistics = initial_;
    published.reset();
}

RivalPilot::RivalPilot(const Installation& game, RivalPath& path)
    : evasion_{175, 1.75f, .0125f, .1f, .02f}, speed_fudge_(.3f), max_bend_(.005f),
      small_deviation_(0), large_deviation_(.25f), slant_(.2f) {
    // G 1012a9a0 / EU 1012a900 registers defaults first. HTL 10001950
    // writes each exact match into the same float, in encounter order.
    const auto file = game.files().find("data/characters/ai_steering_tweak_config.txt");
    if (file != game.files().end()) {
        for (const auto& field : read_settings(file->second)) {
            if (field.name == "ai_evasion_range_sq") evasion_.range_sq = number(field);
            else if (field.name == "ai_evasion_short_sq") evasion_.short_sq = number(field);
            else if (field.name == "ai_evasion_too_short_sq") evasion_.too_short_sq = number(field);
            else if (field.name == "ai_evasion_curve_modifier") evasion_.curve_modifier = number(field);
            else if (field.name == "ai_evasion_factor") evasion_.factor = number(field);
            else if (field.name == "ai_speed_fudge_factor") speed_fudge_ = number(field);
            else if (field.name == "ai_squat_max_path_bend") max_bend_ = number(field);
            else if (field.name == "small_deviation_compensation") small_deviation_ = number(field);
            else if (field.name == "large_deviation_compensation") large_deviation_ = number(field);
            else if (field.name == "surface_slant_compensation") slant_ = number(field);
        }
    }
    jump_init_ = initial_jump_fraction(read_settings(game.require("Data/Characters/plrgencnf.txt")));
    if (jump_init_ == 1) throw std::runtime_error("Invalid AI jump magnitude range");
    restart(path);
}

std::size_t RivalPilot::next_jump(std::size_t from) const {
    const auto& tags = path_->track.tags;
    while (from < tags.size() && tags[from] != 2) ++from;
    return from;
}

void RivalPilot::restart(RivalPath& path) {
    // Grid placement (G 1007a5d6) binds the input through 10084380.
    // Its +8 reset (US 1012c9cc, EU 1012c92c) overwrites the constructor's
    // provisional point 6 or 2 with zero, but keeps the first jump marker.
    path_ = &path;
    cursor_ = 0;
    jump_ = next_jump(0);
    command_ = {};
    stalls_ = cooldown_ = blink_phase_ = 0;
    trick_chosen_ = simplify_next_ = crowded_ = false;
}

void RivalPilot::recover(const HeightField& terrain, glm::vec3 position) {
    // G 1012c30e..398 / EU 1012c26e..2f8: the first candidate must
    // also beat the search limit. Compare before rounding the new best.
    const auto& points = path_->track.points;
    const auto rider = xz(position);
    std::size_t nearest = points.size();
    float best = 1e10f;
    for (std::size_t i = 0; i < points.size(); ++i) {
        const double distance = squared(xz(points[i]) - rider);
        if (distance < best) { best = float(distance); nearest = i; }
    }
    if (nearest == points.size()) throw std::runtime_error("No AI route point within recovery range");
    // G 1012c411..441, c514: advance even when too close to the end to warp.
    // The loader appends no sentinel. Bound both scans by the actual records.
    cursor_ = std::max(cursor_, nearest) + 1;
    while (cursor_ < points.size() && path_->track.tags[cursor_] == 3) ++cursor_;
    if (cursor_ >= points.size() || nearest + 4 > points.size()) return;
    const auto& point = points[cursor_];
    // G 1012c641..68c: aim from the spawn, but search from nearest + 2,
    // even when that point lies behind the new cursor. HTL 10005cd0 tests
    // exact equality; a short nonzero heading still goes to start_body.
    for (std::size_t i = nearest + 2; i < points.size(); ++i) {
        if (points[i].x == point.x && points[i].z == point.z) continue;
        const auto direction = xz(points[i]) - xz(point);
        const float height = float(ride_surface_height(terrain, point.x, point.z) + 2);
        command_.teleport = RideSpawn{{point.x, height, point.z}, glm::vec3(direction)};
        cooldown_ = 500;
        // US 1012c698 / EU 1012c5f8: count only actual warps, on the shared route.
        auto& teleports = path_->statistics.teleports;
        teleports = std::int32_t(std::uint32_t(teleports) + 1u);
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
    // G 1012b74f..778 / EU 1012b6af..6d8: no clamp before asin.
    // A coincident target gives 0 * Inv_Sqrt(0); rounded rider axes
    // can also put the sine outside the domain. Keep that unordered
    // turn through the passing corrections, until the axis clamp.
    float angle = std::numeric_limits<float>::quiet_NaN();
    if (length_sq > 0) {
        const double sine = glm::dot(right, glm::dvec3(aim)) * ride_inverse_root(length_sq);
        if (std::abs(sine) <= 1) angle = float(std::asin(sine));
    }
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
    return visible_rival(*this, rider, float(squared(glm::dvec3(rider) - glm::dvec3(eye))));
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
    // US/EU 10014e01..0e compare the divided squared cosine. Moving the
    // denominator to the other side can change the decision at the boundary.
    return distance_sq > 0 && double(projected) * projected / distance_sq > cosine_squared;
}

RivalCommand RivalPilot::drive(const HeightField& terrain, const RivalFrame& rider,
                               std::span<const RivalFrame> others, const RecoveryView& view, std::uint32_t& seed,
                               float elapsed) {
    auto& keys = command_.keys;
    command_.teleport.reset();
    command_.brake = 0;
    // G 10129efc..9ff3 reads the *previous* steering decision before
    // dispatching input. Only the AI-only heuristic viewer (10125382 /
    // EU 101252e2) bypasses this policy. Races keep solids within 5 m,
    // or 80 m in view.
    const float distance_sq = float(squared(glm::dvec3(rider.position) - glm::dvec3(view.eye)));
    const bool visible = visible_rival(view, rider.position, distance_sq);
    command_.simplify = simplify_next_ && distance_sq >= 25 && (distance_sq >= 6400 || !visible);
    if (cooldown_) blink_phase_ = (blink_phase_ + 1) % 25;
    command_.blink_hidden = cooldown_ && blink_phase_ < 13;
    // RaceField supplies the human and every other pilot, hence one
    // entry per CPU. G 10129fc8, 1012a330 and 1012b918 share this cut:
    // hide the pose and skip rider contacts and evasion, not scenery.
    crowded_ = others.size() >= 15;
    command_.pose_hidden = crowded_ || !visible || command_.blink_hidden;
    // US 1012b3ca / EU 1012b32a: copy the raw timer before any early exit.
    // A latched finish republishes on every dispatch, even if a faster pilot
    // has already reported on this path (10126eb0 / 10126e10).
    auto& path = *path_;
    path.statistics.seconds = elapsed;
    if (rider.terminal) {
        path.published = path.statistics;
        // Crossing armed the separate turn override (G 100855cf). The
        // pilot only posts the route result; its raw gesture axes remain held.
        keys = keys.finish_turn();
        return command_;
    }
    const auto& points = path.track.points;
    if (cursor_ + 3 >= points.size()) {
        // US 1012b415 / EU 1012b375: coast on entry to this span.
        // Leave the previous buttons alone; the finish latch is separate.
        keys.steering = 0;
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
    // US 1012b5ea / EU 1012b54a clear the trick button and choice latch.
    trick_chosen_ = keys.trick = false;
    const glm::vec3 position(p);
    float steering = steer(terrain, rider, glm::vec3(b + t * bc) - position, glm::vec3(a + t * ab) - position);
    const auto& tags = path.track.tags;
    // US 1012b8f0 / EU 1012b850: use the same three points as the
    // steering projection, even when this update advanced the cursor.
    if (tags[i] == 3 || tags[i + 1] == 3 || tags[i + 2] == 3) simplify_next_ = false;
    if (!crowded_)
        steering = evade_rivals(rider, others, steering, evasion_, simplify_next_);

    // US 1012b9aa: a normal steering update clears both trick axes.
    keys.horizontal = keys.longitudinal = 0;
    // Input +05 requests a start push; +04 requests a squat. KeyboardState
    // names those bytes crouch and push respectively.
    auto& parameters = path.parameters;
    const float speed = rider.speed, limit = parameters[i + 1];
    // A crowded field skips the early clamp. G 1012ba16 and 1012ba61
    // accept unordered turns (C0); the brake override at 1012bb34 does not.
    const float magnitude = std::abs(steering);
    keys.crouch = speed < 10 && !(magnitude >= .3);
    keys.push = !(magnitude >= .2) && (limit < 10 || limit >= speed) &&
                path_bend(ab, bc, ab_squared) < max_bend_;
    if (tags[i] == 1 && !keys.jump) {
        // G 1012ba87: read A/B from before the crossing, but write the
        // learned speeds at the already advanced cursor and its successor.
        if (limit < 10 && tags[i + 1] != 2) {
            parameters[cursor_] = float((1. + speed_fudge_) * speed);
            parameters[cursor_ + 1] = speed * 2;
        } else if (speed > 5 && speed > parameters[i]) {
            command_.brake = (speed - parameters[i]) * .5f;
            if (magnitude > .25) steering = std::copysign(.99f, steering);
        }
    }

    // US 1012bbd5 / EU 1012bb35: commit the old marker's button
    // before scanning for the next tag 2. Reaching the marker releases
    // the button, but only moving past it changes the target.
    keys.jump = false;
    if (jump_ < points.size()) {
        const double threshold = (double(parameters[jump_]) - jump_init_) / (1. - jump_init_) * speed * 4;
        keys.jump = cursor_ < jump_ && float(squared(xz(points[jump_]) - p)) < threshold;
        if (cursor_ > jump_) jump_ = next_jump(jump_ + 1);
    }
    // G 1012bc54: the low stop also catches unordered values.
    if (crowded_) steering = std::isnan(steering) ? -1.f : std::clamp(steering, -1.f, 1.f);
    keys.steering = steering;
    return command_;
}
} // namespace boarder
