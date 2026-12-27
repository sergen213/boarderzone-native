#include "halfpipe.hpp"
#include "rider_config.hpp"
#include <cmath>
#include <glm/geometric.hpp>
#include <limits>
#include <stdexcept>

namespace boarder {
namespace {
using glm::vec3;
using glm::dvec3;

// G 10169bcc: test successively shorter flights. The next tick resumes at
// the first time which did not reach the ground on the previous tick.
constexpr float forecasts[] = {3.2f, 3, 2.8f, 2.6f, 2.4f, 2.2f, 2, 1.8f, 1.6f, 1.4f, 1.2f, 1,
    .8f, .6f, .5f, .45f, .4f, .35f, .3f, .25f, .2f, .15f, .12f, .1f, .08f, .06f, .04f, .02f};

double squared(vec3 v) {
    return double(v.z) * v.z + double(v.y) * v.y + double(v.x) * v.x;
}
vec3 normalize_axis(vec3 v) {
    return vec3(dvec3(v) * ride_inverse_root(float(squared(v))));
}
vec3 cross_axis(vec3 a, vec3 b) {
    return vec3(glm::cross(dvec3(a), dvec3(b)));
}

// G 1011eeb0: the sign of w participates in the choice of landing stance.
// For a negative trace the largest diagonal chooses the positive component.
struct Correction { float w; vec3 axis; };
Correction correction(const RideBasis& m) {
    const double trace = double(m[4]) + m[8] + m[0];
    const dvec3 skew(double(m[7]) - m[5], double(m[2]) - m[6], double(m[3]) - m[1]);
    if (trace >= 0) {
        const double root = std::sqrt(trace + 1);
        return {float(root * .5), vec3(skew * (.5 / root))};
    }
    int i = m[4] > m[0] ? 1 : 0;
    if (m[8] > m[4 * i]) i = 2;
    const int j = (i + 1) % 3, k = (i + 2) % 3;
    const double others = double(m[4 * j]) + m[4 * k];
    const double root = std::sqrt(1 + (m[4 * i] - (i == 0 ? float(others) : others)));
    vec3 axis;
    axis[i] = float(root * .5);
    axis[j] = float((double(m[3 * i + j]) + m[3 * j + i]) * (.5 / root));
    axis[k] = float((double(m[3 * i + k]) + m[3 * k + i]) * (.5 / root));
    return {float(skew[i] * (.5 / root)), axis};
}

// G 1008080f and 100808b3 spill the Y and Z squares before testing
// the first stance. The opposite stance uses the ordinary full sum.
bool normalize_landing_axis(vec3& axis) {
    const double xx = double(axis.x) * axis.x;
    const float yy = axis.y * axis.y, zz = axis.z * axis.z;
    // G 10080844 also rejects unordered lengths. Coincident flight samples
    // can produce an undefined direction when normalizing their difference.
    if (!(xx + yy + zz > std::numeric_limits<float>::epsilon())) return false;
    axis = vec3(dvec3(axis) * ride_inverse_root(float(double(zz) + yy + xx)));
    return true;
}

// G 100807f0: an unusable flight direction leaves the last correction
// from this forecast pass intact, rather than cancelling it (10080b83).
void update_landing_torque(vec3& torque, vec3 forward, const RideBasis& rotation, vec3 angular, float t, float mass) {
    if (!normalize_landing_axis(forward)) return;
    const auto lateral = cross_axis({0, 1, 0}, forward);
    auto right = lateral;
    if (!normalize_landing_axis(right)) return;
    const auto predicted = multiply_ride_basis(spin_ride_basis(angular * t), rotation);
    const auto stance = [&](vec3 x, vec3 z) {
        const auto down = cross_axis(z, x);
        const RideBasis target{x.x, down.x, z.x, x.y, down.y, z.y, x.z, down.z, z.z};
        return correction(multiply_ride_basis(target, predicted, true));
    };
    const auto first = stance(right, forward);
    const auto second = stance(normalize_axis(-lateral), -forward);
    const auto& chosen = first.w > second.w ? first : second;
    const float gain = float(1 / (1 + double(t) * .5));
    torque = vec3(dvec3(chosen.axis) * (double(mass) * gain * .13f));
}

vec3 pipe_marker_position(const Settings& marker) {
    // G 10097491/1009749d read a static position, not a transformed
    // offset. Both vectors default to zero; the wall discards terrain Y.
    return vector3(marker, "loc", vec3(0)) + vector3(marker, "offset", vec3(0));
}

std::array<PipeWall, 2> read_pipe_walls(const Installation& game, std::string_view directory) {
    const auto objects = read_settings(game.require(std::string(directory) + "object_data.txt"));
    std::array<vec3, 4> points;
    unsigned count = 0;
    for (const auto& entry : objects) {
        if (entry.name != "Fixplane_Point") continue;
        if (count < points.size()) points[count] = pipe_marker_position(entry.children);
        ++count;
        if (count == points.size() && objects.size() < 0x10000) break;
    }
    // G 10097404 masks the count to even *and* to 16 bits before
    // capping it at four. Unfilled pairs retain the seeds from 10097358.
    for (unsigned i = count & 0xfffeu; i < points.size(); ++i)
        points[i] = {float(i), 0, 0};
    return {PipeWall(points[0], points[1]), PipeWall(points[2], points[3])};
}
} // namespace

PipeWall::PipeWall(vec3 first, vec3 last) : begin(first), end(last) {
    // G 1009db80 uses (end - begin) cross (0, 10, 0). Marker Y is discarded.
    begin.y = end.y = 0;
    const dvec3 segment = dvec3(end) - dvec3(begin);
    const float length_squared = float(glm::dot(segment, segment));
    if (!(length_squared > 0) || !std::isfinite(length_squared))
        throw std::runtime_error("Invalid halfpipe Fixplane_Point pair");
    inverse_length = float(ride_inverse_root(length_squared));
    normal = normalize_axis({float(-segment.z * 10), 0, float(segment.x * 10)});
    projection = float(double(normal.z) * begin.z + double(normal.x) * begin.x);
}

float PipeWall::distance(vec3 position) const {
    // G 1009dcb0 rejects a projection outside the tolerated segment length.
    const float offset = float(double(normal.z) * position.z + double(normal.x) * position.x - projection);
    const vec3 point(position.x - normal.x * offset, 0, position.z - normal.z * offset);
    const auto ratio = [&](vec3 endpoint) {
        const dvec3 delta = dvec3(endpoint) - dvec3(point);
        return std::sqrt(double(float(glm::dot(delta, delta)))) * inverse_length;
    };
    if (float(ratio(begin)) + ratio(end) > 1.01f) return std::numeric_limits<float>::max();
    return offset;
}

HalfpipeRide::HalfpipeRide(const Installation& game, std::string_view directory, const HeightField& surface, float mass)
    : terrain_(surface), walls_(read_pipe_walls(game, directory)), mass_(mass) {
    const auto general = read_settings(game.require("data/characters/plrgencnf.txt"));
    position_gain_ = rider_number(general, "hjf_p_factor", -1);
    velocity_gain_ = rider_number(general, "hjf_d_factor", -1);
    positive_width_ = rider_number(general, "hjf_plane_pos_width", .7f);
    negative_width_ = rider_number(general, "hjf_plane_neg_width", 2);
}

void HalfpipeRide::reset() {
    active_.reset();
    forecast_.reset();
    torque_ = {};
}

vec3 HalfpipeRide::balance_target(vec3 fallback) const {
    return active_ ? -*active_ : fallback;
}

PipeLaunch HalfpipeRide::takeoff(vec3 position) {
    forecast_ = 0;
    for (unsigned i = 0; i < walls_.size(); ++i) {
        const auto& wall = walls_[i];
        if (std::abs(wall.distance(position)) < 3.6f) return {int(i + 1), wall.normal};
    }
    return {};
}

void HalfpipeRide::predict_landing(const RideBody& body, const RideVelocity& velocity) {
    auto& index = *forecast_;
    if (index == std::size(forecasts)) return;
    torque_ = {};
    // G 10080e4d stores t + 1 ms for the velocity term but keeps
    // the unrounded sum on the x87 stack for the full g*t² term.
    const auto displacement = [&](double time) {
        const float gravity = float(time * time * 9.81f);
        return vec3(dvec3(velocity.linear) * double(float(time)) + dvec3(0, gravity, 0));
    };
    while (index < std::size(forecasts)) {
        const float t = forecasts[index];
        const auto delta = displacement(t);
        const auto p = body.position + delta;
        if (ride_surface_height(terrain_, p.x, p.z) >= p.y + .5f) break;
        const auto direction = normalize_axis(displacement(double(t) + .001f) - delta);
        const auto tangent = direction - balance_target({}) * .3f;
        // G 10080d1d spills only X² in this normalization.
        const float length_squared = float(double(tangent.z) * tangent.z + double(tangent.y) * tangent.y +
                                           tangent.x * tangent.x);
        const vec3 forward(dvec3(tangent) * ride_inverse_root(length_squared));
        update_landing_torque(torque_, forward, body.rotation, velocity.angular, t, mass_);
        ++index;
    }
}

void HalfpipeRide::before_turn(RideBody& body, RideVelocity& velocity, const GroundControls& controls,
                               const RideImpulseInputs& inputs) {
    if (!inputs.airborne) return;
    // G 10098aff reads the previous wall before 1009d970 updates it.
    if (forecast_) {
        predict_landing(body, previous_);
        if (allows_direction(controls)) {
            body.angular_momentum += torque_;
            velocity.angular = angular_velocity(body);
        }
    }
    active_.reset();
    for (const auto& wall : walls_) {
        const float offset = wall.distance(body.position);
        if (offset < -negative_width_ || offset > positive_width_) continue;
        const auto n = wall.normal;
        const double approach = double(n.z) * velocity.linear.z + double(n.x) * velocity.linear.x;
        const double impulse = (approach * velocity_gain_ + double(position_gain_) * offset) * mass_;
        apply_ride_impulse(body, velocity, vec3(dvec3(n) * impulse), vec3(0));
        active_ = n;
        break;
    }
}
} // namespace boarder
