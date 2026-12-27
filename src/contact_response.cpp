#include "contact_response.hpp"

#include <algorithm>
#include <cmath>
#include <glm/geometric.hpp>
#include <limits>
#include <stdexcept>

namespace boarder {
namespace {
using glm::dvec3;
using glm::vec3;

// HTL vector operations round at their output, not at each component product.
double dot_zyx(vec3 a, vec3 b) {
    return double(a.z) * b.z + double(a.y) * b.y + double(a.x) * b.x;
}

vec3 unit(vec3 v, float minimum_squared = 0) {
    const float squared = float(dot_zyx(v, v));
    if (minimum_squared && !(squared > minimum_squared)) throw std::runtime_error("Degenerate ride orientation");
    return vec3(dvec3(v) * ride_inverse_root(squared));
}

vec3 cross_product(vec3 a, vec3 b) {
    return vec3(glm::cross(dvec3(a), dvec3(b)));
}

vec3 column(const RideBasis& basis, int i) {
    return {basis[i], basis[i + 3], basis[i + 6]};
}

vec3 transform(const RideBasis& basis, vec3 v) {
    vec3 result;
    for (int row = 0; row < 3; ++row) {
        const double x = double(basis[row * 3]) * v.x;
        const double y = double(basis[row * 3 + 1]) * v.y;
        const double z = double(basis[row * 3 + 2]) * v.z;
        result[row] = float(row == 0 ? z + y + x : z + x + y);
    }
    return result;
}

// G 1009c0a0: rotate the old forward vector through the change in board
// direction. The angle is asin(|cross|), not the angle from a dot product.
vec3 corrected_forward(vec3 forward, vec3 original, vec3 corrected) {
    const auto from = unit(original), to = unit(corrected);
    // HTL 100054a0 keeps all three differences in registers until squared.
    const dvec3 delta = dvec3(to) - dvec3(from);
    if (delta.z * delta.z + delta.y * delta.y + delta.x * delta.x < .000005f) return forward;
    const auto axis = cross_product(from, to);
    const float squared = float(glm::dot(dvec3(axis), dvec3(axis)));
    const float sine = std::min(std::sqrt(squared), 1.f);
    // G 1009c1d3 spills x² and y², but not z², before the inverse root.
    const double root_input = double(axis.z) * axis.z + axis.y * axis.y + axis.x * axis.x;
    const float reciprocal = float(ride_inverse_root(float(root_input)));
    const vec3 spin(dvec3(axis) * (std::asin(double(sine)) * reciprocal));
    return spin_ride_vector(spin, forward);
}

// G 1009d760 blends the down-facing terrain normal toward positive world Y
// only when steering against the signed lateral component of motion.
vec3 target_down(vec3 terrain_normal, vec3 velocity, float steering) {
    const dvec3 down = -dvec3(terrain_normal), vertical(0, 1, 0);
    const auto side = glm::cross(down, vertical);
    if (side.z * velocity.z + side.y * velocity.y + side.x * velocity.x > 0) steering = -steering;
    const double weight = double(std::max(steering, 0.f)) * .65f;
    return unit(vec3(down * double(float(weight)) + vertical * double(float(1 - weight))));
}

bool tip_below_terrain(const RideBody& body, const HeightField& terrain, float height, bool positive) {
    // G 1009a1e4 / 1009a2a8: test a second point above and just beyond this tip.
    const double z = positive ? .42f + .025f : -.42f - .025f;
    const vec3 point(dvec3(column(body.rotation, 1)) * double(height - .21f) +
                     dvec3(column(body.rotation, 2)) * z + dvec3(body.position));
    return ride_surface_height(terrain, point.x, point.z) < point.y;
}

void adjust_for_drag(std::array<vec3, 4>& relative, const RideBody& body, vec3 velocity,
                     const BoardContact& contact, const HeightField& terrain,
                     const ContactResponseInputs& inputs, bool falling) {
    const auto& probes = contact.probes;
    const double drag = std::min(inputs.friction_factor * .00175f, double(.0025f));
    if (falling) {
        for (std::size_t i = 0; i < probes.size(); ++i)
            if (probes[i].corrected) relative[i] = vec3(dvec3(relative[i]) - dvec3(velocity) * double(float(drag)));
    } else if (!inputs.suppress_tip_drag && !probes[0].corrected && probes[1].corrected != probes[2].corrected) {
        const int tip = probes[1].corrected ? 1 : 2;
        if (tip_below_terrain(body, terrain, inputs.heights[tip], tip == 1))
            relative[tip] = vec3(dvec3(relative[tip]) - dvec3(velocity) * double(float(drag * .7f)));
    }
}

// G 10015dc0. Derive velocities from displacement and orientation change,
// then restore the magnitude of the incoming momentum, not the new velocity.
void reconstruct_motion(RideBody& body, RideVelocity& velocity, const RideBody& previous,
                        const ContactResponseInputs& inputs) {
    const double rate = 1.f / inputs.seconds;
    const float magnitude_squared = float(glm::dot(dvec3(body.momentum), dvec3(body.momentum)));
    velocity.linear = vec3((dvec3(body.position) - dvec3(previous.position)) * rate);
    body.momentum = velocity.linear * inputs.mass;
    // G 10015e8a measures the change BEFORE restoring momentum's magnitude.
    // This feeds the jump load, even on the first frame touching the snow.
    const vec3 force((dvec3(body.momentum) - dvec3(previous.momentum)) * rate);
    velocity.acceleration = force * body.inverse_mass;
    if (dot_zyx(body.momentum, body.momentum) > std::numeric_limits<float>::epsilon()) {
        const double scale = std::sqrt(double(magnitude_squared)) * ride_inverse_root(float(dot_zyx(body.momentum, body.momentum)));
        body.momentum = vec3(dvec3(body.momentum) * scale);
    }

    RideBasis change;
    for (std::size_t i = 0; i < change.size(); ++i)
        change[i] = (body.rotation[i] - previous.rotation[i]) * float(rate);
    const auto spin = multiply_ride_basis(change, body.rotation, true);
    velocity.angular = {spin[7], spin[2], spin[3]};
    const auto world_inertia = multiply_ride_basis(multiply_ride_basis(body.rotation, inputs.inertia), body.rotation, true);
    body.angular_momentum = transform(world_inertia, velocity.angular);
}

// G 1009acbb–1009aff6. Rate only the initial momentum change; the body
// receives another squared factor, with the intermediate momentum rounded.
vec3 landing_impact(RideBody& body, vec3 normal, vec3 velocity, float mass) {
    const auto tangent = [normal](vec3 v) { return cross_product(cross_product(normal, v), normal); };
    const auto along = tangent(velocity);
    const float tangent_speed = std::sqrt(float(dot_zyx(along, along)));
    const double speed = std::sqrt(double(float(dot_zyx(velocity, velocity))));
    const double ratio = (tangent_speed == 0 ? .01f : tangent_speed) / (speed == 0 ? .01f : speed);
    const double factor = std::clamp(ratio, double(.1f), 1.);
    const auto incoming = body.momentum;
    body.momentum = vec3(dvec3(incoming) * factor);
    auto change = body.momentum - incoming;
    body.momentum = vec3(dvec3(body.momentum) * (factor * factor));

    // Horizontal loss counts less, but a sideways or steep landing hits
    // harder. Project the board onto the snow, not the incoming velocity.
    change.x *= .7f;
    change.z *= .7f;
    const auto forward = travel_direction(tangent(column(body.rotation, 2)));
    const double alignment = dot_zyx(forward, travel_direction(velocity));
    const double gain = 1. / (alignment * alignment * .4f + .6f);
    return local_impact_velocity(body.rotation, vec3(dvec3(change) * gain), mass);
}

void airborne_balance(RideBody& body, const ContactResponseInputs& inputs, bool halfpipe) {
    const auto axis = cross_product(column(body.rotation, 1), inputs.airborne_target);
    const double x = double(axis.x) * axis.x, y = double(axis.y) * axis.y, z = double(axis.z) * axis.z;
    vec3 target(0);
    if (x + z + y > std::numeric_limits<float>::epsilon()) {
        const float strength = inputs.mass * (halfpipe ? .15f : .05f);
        const float squared = float(x + (double(float(z)) + float(y)));
        target = vec3(dvec3(axis) * (strength * ride_inverse_root(squared)));
    }
    const float retained = halfpipe ? .975f : .99f;
    body.angular_momentum = vec3(dvec3(target) * double(1.f - retained) + dvec3(body.angular_momentum) * double(retained));
}
} // namespace

glm::vec3 local_impact_velocity(const RideBasis& rotation, glm::vec3 impulse, float mass) {
    // G 10099b1e and 1009afb0 keep the reciprocal live across all three axes.
    return vec3(dvec3(ride_local_vector(rotation, impulse)) * (1. / mass));
}

void limit_ride_angular_momentum(RideBody& body, float mass) {
    const float limit = mass + mass;
    const double squared = glm::dot(dvec3(body.angular_momentum), dvec3(body.angular_momentum));
    if (squared >= double(limit) * limit)
        body.angular_momentum = vec3(dvec3(body.angular_momentum * limit) * ride_inverse_root(float(squared)));
}

ContactResponse apply_contact_response(RideBody& body, RideVelocity& velocity, const RideBody& previous,
                                       const BoardContact& contact, const HeightField& terrain,
                                       const ContactResponseInputs& inputs, const GroundControls& controls) {
    const auto& p = contact.probes;
    const bool board = p[0].corrected || p[1].corrected || p[2].corrected;
    ContactResponse result{board, board && p[3].corrected, p[3].corrected && !controls.falling};
    const bool balanced = !p[3].corrected && allows_direction(controls);
    if (contact.no_contact) {
        if (balanced) {
            airborne_balance(body, inputs, controls.halfpipe);
            limit_ride_angular_momentum(body, inputs.mass);
        }
        return result;
    }

    // G 10099fa3–1009a0ac: the three board points are summed and stored
    // before adding the upper point. Drag affects offsets, not this centroid.
    const vec3 sum(dvec3(p[1].corrected_position) + dvec3(p[0].corrected_position) + dvec3(p[2].corrected_position));
    const vec3 centroid((dvec3(sum) + dvec3(p[3].corrected_position)) * .25);
    std::array<vec3, 4> relative;
    for (std::size_t i = 0; i < p.size(); ++i) relative[i] = p[i].corrected_position - centroid;
    adjust_for_drag(relative, body, velocity.linear, contact, terrain, inputs, controls.falling || result.started_fall);

    // The two half-spans are doubled separately at G 1009a486/1009a4ab.
    const auto rear = (relative[0] - relative[2]) * 2.f;
    const auto front = (relative[1] - relative[0]) * 2.f;
    const auto span = rear + vec3(dvec3(relative[1]) + dvec3(front) - dvec3(relative[2]));
    const auto original = column(body.rotation, 2);
    const auto tilted = corrected_forward(original, p[1].position - p[2].position, span);
    const auto forward = unit(vec3(dvec3(original) * double(.2f) + dvec3(tilted) * double(.8f)));
    auto down = relative[0] - relative[3];
    if (balanced || inputs.was_airborne) {
        const auto normal = ride_surface_normal(terrain, body.position.x, body.position.z);
        if (inputs.was_airborne)
            result.landing_velocity_change = landing_impact(body, normal, velocity.linear, inputs.mass);
        if (balanced) {
            const auto target = target_down(normal, velocity.linear, controls.steering);
            constexpr float keep = .995f;
            down = unit(vec3(dvec3(column(body.rotation, 1)) * double(keep) + dvec3(target) * double(1.f - keep)));
        }
    }
    const auto right = unit(cross_product(down, forward));
    down = cross_product(forward, right);
    body.rotation = {right.x, down.x, forward.x, right.y, down.y, forward.y, right.z, down.z, forward.z};

    vec3 offset, local;
    if (balanced) {
        const vec3 board_sum(dvec3(relative[1]) + dvec3(relative[0]) + dvec3(relative[2]));
        offset = board_sum * (1.f / 3.f);
        local = down * inputs.heights[0];
    } else {
        // G 1009a8c1: reconstruct the free endpoint when only one of the
        // centre/upper pair was moved, preserving their local separation.
        auto centre = relative[0], upper = relative[3];
        if (p[0].corrected != p[3].corrected) {
            // HTL 100054a0 squares the unrounded local Y difference.
            // G 1009a8e6 / 1009a94c stores that square before taking its root.
            const double delta = double(inputs.heights[0]) + .6f;
            const double separation = std::sqrt(float(delta * delta));
            if (p[0].corrected) upper = vec3(dvec3(centre) - dvec3(down) * separation);
            else centre = vec3(dvec3(upper) + dvec3(down) * separation);
        }
        offset = vec3((dvec3(upper) + dvec3(centre)) * .5);
        local = down * (inputs.heights[0] - .6f) * .5f;
    }
    const vec3 fitted(dvec3(offset) + dvec3(centroid) - dvec3(local));
    body.position = vec3(dvec3(body.position) * double(.2f) + dvec3(fitted * .8f));
    reconstruct_motion(body, velocity, previous, inputs);
    limit_ride_angular_momentum(body, inputs.mass);
    return result;
}

void orthonormalize_ride_rows(vec3& first, vec3& second, vec3& third, float minimum_squared) {
    first = unit(first, minimum_squared);
    second = unit(vec3(dvec3(second) - dvec3(first) * dot_zyx(first, second)), minimum_squared);
    // HTL 10007534 spills only the first of the last row's two projections.
    const auto projection = dvec3(first) * double(float(dot_zyx(first, third))) + dvec3(second) * dot_zyx(second, third);
    third = unit(vec3(dvec3(third) - projection), minimum_squared);
}

void finalize_ride_rotation(RideBasis& rotation) {
    vec3 first(rotation[0], rotation[1], rotation[2]), second(rotation[3], rotation[4], rotation[5]);
    vec3 third(rotation[6], rotation[7], rotation[8]);
    orthonormalize_ride_rows(first, second, third);
    rotation = {first.x, first.y, first.z, second.x, second.y, second.z, third.x, third.y, third.z};
}
} // namespace boarder
