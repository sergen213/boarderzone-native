#include "ride_legs.hpp"
#include "career.hpp"
#include "downhill.hpp"
#include "replay_animation.hpp"
#include "world_config.hpp"
#include <algorithm>
#include <cmath>
#include <glm/geometric.hpp>
#include <limits>

namespace boarder {
namespace {
// G 1008e4c0: the projected half-width comes from the helper triangle
// in local space. It is zero on a flat board, independent of body roll.
float edge_height(const RideLegPose& pose, float half_width) {
    const glm::dvec3 left(pose.left_helper), right(pose.right_helper), tip(pose.triangle);
    const glm::vec3 normal(glm::cross(left - tip, right - tip));
    const glm::vec3 across(glm::cross(glm::dvec3(pose.left_helper - pose.right_helper), glm::dvec3(normal)));
    const glm::dvec3 axis(across);
    const float squared = float(axis.z * axis.z + axis.y * axis.y + axis.x * axis.x);
    return float(std::abs(axis.y * ride_inverse_root(squared)) * half_width);
}

// G 1008e6e2 and 1009dfc0: the foot offset is vertical in world space.
// Scenery uses the raw depth of the corresponding longitudinal board probe,
// not the selected, clamped penetration used in the earlier contact response.
float penetration(const HeightField& terrain, const RideBody& body, glm::vec3 foot,
                  float foot_offset, float scenery) {
    const auto& r = body.rotation;
    auto point = body.position;
    for (int i = 0; i < 3; ++i) {
        point[i] = float(double(r[3*i]) * foot.x + double(r[3*i+1]) * foot.y +
                         double(r[3*i+2]) * foot.z + point[i]);
    }
    point.y += foot_offset;
    const double depth = point.y - ride_surface_height(terrain, point.x, point.z);
    const bool hit = scenery <= std::numeric_limits<float>::max() / 2;
    if (depth < 0) return hit ? scenery : 0.f;
    return hit ? std::max(float(depth), scenery) : float(depth);
}

// G 100d2eb0: approach by an absolute step, snapping at or inside it.
float approach(float current, float target, float step) {
    const double delta = double(target) - current;
    if (std::abs(delta) <= step) return target;
    return current + std::copysign(step, float(delta));
}
} // namespace

RideLegs::RideLegs(const Installation& game)
    : RideLegs(read_settings(game.require("data/characters/plrgencnf.txt"))) {}

// G 10090f43..100911b9 supplies defaults; 100898e8 builds both gains.
RideLegs::RideLegs(const Settings& settings)
    : foot_offset_(number(settings, "foot_offset", .2f)),
      max_amplitude_(number(settings, "tremor_max_amplitude", .032f)),
      relative_frequency_(number(settings, "tremor_relative_freq", .01f)),
      speed_gain_(number(settings, "tremor_damp_start_speed", 6), 0,
                  number(settings, "tremor_damp_end_speed", 28), 1),
      acceleration_gain_(number(settings, "tremor_damp_start_acc", 10),
                         number(settings, "tremor_damp_rel_min_acc", .5f),
                         number(settings, "tremor_damp_end_acc", 20), 1) {
    if (relative_frequency_ < 0) throw std::runtime_error("Negative tremor_relative_freq");
    const float minimum = number(settings, "tremor_min_amplitude", .015f);
    min_fraction_ = max_amplitude_ == 0 ? 0 : std::clamp(minimum / max_amplitude_, 0.f, 1.f);
}

// G 1008e9d0: no vibration until the first complete cycle. Discard
// overshoot and take one draw even if the current gain or amplitude is zero.
double RideLegs::tremor(float speed, float acceleration, std::uint32_t& seed) {
    if (phase_ > 1) {
        phase_ = 0;
        const double fraction = double(career_random(seed) & 1023u) * (1.f / 1023);
        amplitude_ = float((min_fraction_ + fraction * (1. - min_fraction_)) * max_amplitude_);
    }
    const double quarter = 4. * phase_;
    const double wave = quarter > 3 ? quarter - 4 : quarter > 1 ? 2 - quarter : quarter;
    phase_ = float(phase_ + double(relative_frequency_) * speed);
    return wave * (acceleration_gain_(acceleration) * amplitude_ * speed_gain_(speed));
}

void RideLegs::reset() {
    left_ = right_ = fall_shift_ = 0;
    phase_ = amplitude_ = 0;
    sample_ = true;
}

float RideLegs::step(ReplayAnimation& frame, int probe_state, const RideLegPose& pose, float half_width,
                     const RideSurface& surface, const DownhillState& ride, const DownhillResult& result,
                     std::uint32_t& seed) {
    // G 1008e5d0 increments before checking parity. Even ticks publish
    // the held offsets again, including when the state has just changed.
    if (sample_) {
        float left = .05f, right = .05f, rate = .035f;
        // Morph-state virtual +1c (G 10089ae4..10089cde), gated by +370.
        if (!ride.motion.no_contact && (probe_state == 1 || probe_state == 3 || probe_state == 9)) {
            const auto& body = ride.body;
            const auto tile = surface.sample(body.position.x, body.position.z).tile;
            // Keep both independent byte weights in extended precision until
            // the speed-dependent terms spill at G 1008e803..1008e8d2.
            constexpr double unit = 1.f / 255.f;
            const double snow = tile.first_weight * unit * surface.material(tile.first).snow_depth_player +
                                tile.second_weight * unit * surface.material(tile.second).snow_depth_player;
            const auto& v = ride.motion.published_velocity;
            const auto& r = body.rotation;
            const double speed = double(v.z) * r[8] + double(v.y) * r[5] + double(v.x) * r[2];
            const double relief = std::min(std::abs(speed) * .05f, double(.6f));
            const bool left_leads = (speed > 0) != frame.flip_output_z;
            const float leading = float((relief - 1) * snow);
            const float trailing = float((relief * .5 - 1) * snow);
            const float edge = edge_height(pose, half_width);
            const auto depth = [&](glm::vec3 foot, int index, float sink) {
                return float(double(penetration(surface.terrain(), body, foot, foot_offset_,
                                                result.scenery[index].depth)) + sink + edge);
            };
            left = depth(pose.left_foot, 1, left_leads ? leading : trailing);
            right = depth(pose.right_foot, 2, left_leads ? trailing : leading);
            rate = .07f;
        }
        left_ = approach(left_, left, rate);
        right_ = approach(right_, right, rate);
    }
    sample_ = !sample_;

    // G 1008e96f: remove the common displacement before the replay IK
    // scale conversion. Only the origin shift is limited from below.
    const double shift = std::max((double(left_) + right_) * .5, double(-.1f));
    frame.left_leg_adjustment = float(left_ - shift);
    frame.right_leg_adjustment = float(right_ - shift);
    // G 1008e9b9 stores pose +30 before the fall adjustment.
    const float terrain_y = float(ride.body.position.y - shift);
    // G 1008da68..93: independent of terrain sample parity. Air and fall
    // suspend the wave; the joint correction never feeds back into height.
    if (!ride.motion.no_contact && !result.falling) {
        const auto offset = tremor(ride.motion.speed, ride.motion.acceleration, seed);
        frame.left_leg_adjustment = float(frame.left_leg_adjustment + offset);
        frame.right_leg_adjustment = float(frame.right_leg_adjustment + offset);
    }
    // G 1008dab7..1008dad7 applies the fall shift even while airborne.
    fall_shift_ = approach(fall_shift_, result.falling ? .32f : 0.f, .01f);
    return terrain_y - fall_shift_;
}
} // namespace boarder
