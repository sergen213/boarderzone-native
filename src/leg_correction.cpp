#include "leg_correction.hpp"
#include "ride_forces.hpp"

#include <array>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace boarder {
namespace {
// Keep the register expressions in double, but pass float vectors between
// the game and HTL. In particular, a nearly straight knee can round to pi.
glm::dvec3 stored(glm::dvec3 v) {
    return {float(v.x), float(v.y), float(v.z)};
}

float squared_length(glm::dvec3 v) {
    return float((v.z * v.z + v.y * v.y) + v.x * v.x);
}

// HTL 10005e90 takes a rotation vector, not separate angle and axis.
// Use its stored angle with the sampler's unit quaternion representation.
glm::dquat spin(glm::dvec3 vector) {
    const float squared = float((vector.x * vector.x + vector.y * vector.y) + vector.z * vector.z);
    if (squared == 0) return {1, 0, 0, 0};
    const double angle = float(squared * ride_inverse_root(squared));
    return glm::angleAxis(angle, glm::normalize(vector));
}
} // namespace
std::optional<LegCorrection> bind_leg_correction(const std::map<std::string_view, std::uint32_t>& indices,
                                                double uniform_scale) {
    // Supreme_Game 1007da89..1007de86, resolved against def_skl at 1007dff7.
    constexpr std::array<std::string_view, 6> names{
        "Bip01 R Thigh", "Bip01 R Calf", "Bip01 R Foot", "Bip01 L Thigh", "Bip01 L Calf", "Bip01 L Foot"};
    std::array<std::uint32_t, names.size()> joints;
    std::size_t count = 0;
    for (const auto name : names) {
        if (const auto found = indices.find(name); found != indices.end()) joints[count++] = found->second;
    }
    if (count == 0) return std::nullopt;
    if (count != names.size()) throw std::runtime_error("Incomplete rider leg chains");
    return LegCorrection({joints[0], joints[1], joints[2]}, {joints[3], joints[4], joints[5]}, uniform_scale);
}

void LegCorrection::bend(Leg leg, double adjustment) {
    const auto thigh = leg.knee - leg.hip;
    const auto calf = leg.ankle - leg.knee;
    const auto hip = stored(leg.hip);
    const auto knee = stored(leg.knee);
    const auto ankle = stored(leg.ankle);
    const double upper = float(std::sqrt(double(squared_length(knee - hip))));
    const double lower = float(std::sqrt(double(squared_length(ankle - knee))));
    const double distance = std::sqrt(double(squared_length(ankle - hip)));

    // G 1007e169..1007e1af retains the original reach in a register, but
    // stores the adjusted reach before limiting extension, then compression.
    const double target = std::max(25.0f, std::min(float(distance - adjustment), float(upper + lower - 10)));

    // G 1007e1b3..1007e34d. The new hip uses the unspilled target square;
    // the new knee reloads that square from a float, as for the old knee.
    const double upper_squared = float(upper * upper);
    const double lower_squared = float(lower * lower);
    const double sum = float(upper_squared + lower_squared);
    const double twice_product = float(2 * upper * lower);
    const auto angle = [](double cosine) {
        return double(float(std::acos(double(std::clamp(float(cosine), -1.0f, 1.0f)))));
    };
    const double old_squared = float(distance * distance);
    const double new_squared = target * target;
    const double old_hip = angle((upper_squared + old_squared - lower_squared) / (2 * upper * distance));
    const double new_hip = angle((upper_squared + new_squared - lower_squared) / (2 * upper * target));
    const double old_knee = angle((sum - old_squared) / twice_product);
    const double new_knee = angle((sum - float(new_squared)) / twice_product);

    // G 1007e351..1007e426. Rotate_Base reads each joint's cached global
    // basis (BNI 10003560). The foot's terms cancel only in exact arithmetic.
    constexpr double pi = std::numbers::pi_v<float>;
    const double old_foot = float(pi - old_hip - old_knee);
    const double hip_change = float(new_hip - old_hip);
    const double calf_change = float(new_knee - old_knee + hip_change);
    const double foot_change = pi - new_hip - new_knee - old_foot + calf_change;
    if (hip_change == 0 && calf_change == 0 && foot_change == 0) return;

    const auto normal = stored(glm::cross(knee - hip, ankle - hip));
    const float area_squared = squared_length(normal);
    if (!(area_squared > 0)) throw std::runtime_error("Degenerate rider leg plane");
    const auto axis = stored(-normal * ride_inverse_root(area_squared));
    const auto turn_thigh = spin(stored(axis * hip_change));
    const auto turn_calf = spin(stored(axis * calf_change));
    leg.thigh_rotation = glm::normalize(turn_thigh * leg.thigh_rotation);
    leg.calf_rotation = glm::normalize(turn_calf * leg.calf_rotation);
    leg.knee = leg.hip + turn_thigh * thigh;
    leg.ankle = leg.knee + turn_calf * calf;
    if (foot_change != 0)
        leg.foot_rotation = glm::normalize(spin(stored(axis * foot_change)) * leg.foot_rotation);
}

void LegCorrection::correct(Leg right, Leg left, const ReplayAnimation& current, const ReplayAnimation& next,
                            double fraction) const {
    // G 1008dde1..1008de45: interpolate each signed distance before solving.
    const auto span = [&] { return stored(stored(left.ankle) - stored(right.ankle)); };
    const auto original = span();
    const double weight = float(fraction);
    const double previous = 1 - weight;
    // Only the second interpolation reloads the previous weight from memory.
    bend(right, float((previous * current.right_leg_adjustment + weight * next.right_leg_adjustment) * inverse_scale_));
    bend(left, float((double(float(previous)) * current.left_leg_adjustment + weight * next.left_leg_adjustment)
                     * inverse_scale_));

    // G 1007e72a..1007e7e7 and 1007e430: asin of the cross magnitude,
    // not the full shortest-arc angle. Both feet receive the same rotation.
    const auto corrected = span();
    if (corrected == original) return;
    const auto direction = [](glm::dvec3 v) {
        return stored(v * double(float(ride_inverse_root(squared_length(v)))));
    };
    const auto normal = stored(glm::cross(direction(original), direction(corrected)));
    const double magnitude = std::sqrt(double(float((normal.x * normal.x + normal.y * normal.y)
                                                   + normal.z * normal.z)));
    if (magnitude < 0.0001f) return;
    if (!std::isfinite(magnitude)) throw std::runtime_error("Degenerate rider foot span");
    const double sine = float(magnitude);
    const auto rotation = spin(stored(stored(normal * (1 / sine)) * std::asin(std::min(sine, 1.0))));
    right.foot_rotation = glm::normalize(rotation * right.foot_rotation);
    left.foot_rotation = glm::normalize(rotation * left.foot_rotation);
}
} // namespace boarder
