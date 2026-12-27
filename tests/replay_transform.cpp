#include "replay_transform.hpp"
#include "replay_readout.hpp"
#include "rider_faces.hpp"
#include <glm/glm.hpp>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;
void check(bool ok, const char* message) {
    if (!ok) throw std::logic_error(message);
}
void check_mirrored_skin() {
    // Two triangles with separate UV corners along their common edge.
    const glm::dvec3 points[] = {{0,0,0}, {0,1,0}, {0,1,1}, {0,0,1}};
    RiderFaces skin;
    skin.indices = {0,1,2, 3,4,5};
    skin.source_vertex = {0,1,2, 2,3,0};
    skin.normals.resize(4);
    const glm::mat3 turn{{0,0,-1}, {0,1,0}, {1,0,0}};
    for (bool flip : {true, true, false, false, true}) {
        skin.update(points, flip);
        const auto world = turn * glm::mat3(skeleton_to_recording(flip));
        const auto outward = world * glm::vec3(1,0,0);
        const auto corner = [&](unsigned i) {
            const auto vertex = skin.source_vertex[skin.indices[i]];
            check(world * glm::vec3(skin.normals[vertex]) == outward, "Skin normal reversed twice");
            return world * glm::vec3(points[vertex]);
        };
        for (unsigned i : {0u, 3u}) {
            const auto a = corner(i);
            check(glm::cross(corner(i+1) - a, corner(i+2) - a) == outward,
                  "Stance change turned an outward skin face into a back face");
        }
    }
}
void check_fractional_clock() {
    Trajectory route;
    route.points.resize(17);
    route.orientations.resize(17, glm::mat3(1));
    route.points[0].x = 3.03125f;
    route.points[1].x = 3.25f;
    // Rounding either product, or retaining a double complement, gives
    // the next larger float. Both the camera and the rider use HTL's sum.
    constexpr float expected = 0x1.88c28ep+1f;
    check(position_at(route.points, .17).x == expected && replay_transform(route, .17, false)[3].x == expected,
          "Replay placement rounded a product before adding");
    route.points[3].y = 1;
    check(replay_transform(route, 2.1, false)[3].y == 0x1.99998p-4f,
          "Replay fraction was rounded after subtracting the tick index");

    // One third rounds up in the stored cursor. Rounding its complement
    // separately would double the residual just as the rider changes edges.
    constexpr float angles[]{-.25f, .5f};
    check(replay_cant_at(angles, 1. / 3) == 0x1p-27f, "Replay cant used the position weights");
    check(replay_cant_at({}, 0) == 0 && replay_cant_at(angles, -1) == -.25f && replay_cant_at(angles, 2) == .5f,
          "Replay cant extrapolated or read outside the recording");

    // The pose sampler treats a binary32 timestamp of 0.15 s as tick 15.
    // Do not turn to the next heading before the corresponding stance switch.
    route.orientations[16] = {{0, 0, -1}, {0, 1, 0}, {1, 0, 0}};
    check(glm::mat3(replay_transform(route, double(.15f) * 100, false)) == route.orientations[15] &&
          glm::mat3(replay_transform(route, 15.001, false)) == route.orientations[16],
          "Replay heading and pose disagree at a tick boundary");
}
void check_placement() {
    check(std::floor(live_speed_kmh({0, 0, -3.5f})) == 12, "Goofy launch showed a negative speed");
    check(std::floor(live_speed_kmh({-2, 2, -4})) == 17, "Live speed omitted vertical or sideways motion");
    Trajectory route;
    route.points = {{10, -20, 30}, {12, -22, 34}};
    route.orientations = {glm::mat3(1), {{0, 0, -1}, {0, 1, 0}, {1, 0, 0}}};
    const auto speed = replay_readout(route, 0).speed_kmh;
    check(speed && std::abs(*speed - 360 * std::sqrt(24.0)) < 1e-6, "Speed lacks vertical or 100 Hz component");
    check(!replay_readout(route, 1).speed_kmh, "Last sample read surplus record");
    Trajectory timed;
    timed.points.resize(100);
    timed.markers = {8, 21, 93};
    check(replay_readout(timed, 5).elapsed_ticks == 0 && replay_readout(timed, 21).elapsed_ticks == 13 &&
          replay_readout(timed, 99).elapsed_ticks == 85, "Intro or runout counted against the split clock");
    check(replay_readout(timed, 34).displayed_centiseconds() == 25,
          "Marked clock did not reload the original single-precision time");
    timed.markers = {93};
    check(replay_readout(timed, 26).displayed_centiseconds() == 26,
          "The unmarked file clock should be sample-exact");
    check(!replay_readout(timed, 21).marked_clock && replay_readout(timed, 21).elapsed_ticks == 21,
          "Single-marker guide given an invented start time");
    const auto classic = replay_transform(route, .25, false);
    check(glm::mat3(classic) == route.orientations[1] && classic[3] == glm::vec4(10.5, -20.5, 31, 1),
          "Original playback must blend position without turning the board through an intermediate heading");
    check(glm::mat3(replay_transform(route, 0, false)) == route.orientations[0], "Exact sample advanced early");
    auto pose = replay_transform(route, .25, true);
    check(pose[3] == glm::vec4(10.5, -20.5, 31, 1), "Wrong sub-tick position");
    const auto facing = glm::vec3(pose[2]);
    check(glm::distance(facing, glm::normalize(glm::vec3(1, 0, 3))) < 1e-5f, "Board heading transposed");
    // For squared length .625, the HTL reciprocal estimate and refinement
    // round the X component one float above division by a rounded sqrt.
    check(pose[0].x == 0x1.e5b9d2p-1f, "Smoothed heading rounded the row length before normalization");
    check(std::abs(glm::determinant(glm::mat3(pose)) - 1) < 1e-5f, "Blending shrank the rider");
    check(replay_transform(route, -1, false)[3].x == 10 && replay_transform(route, 2, true)[3].z == 34,
          "Sample extrapolated past endpoints");
    const glm::vec4 point(1, 2, 3, 1);
    check(skeleton_to_recording(false) * point == glm::vec4(-2, -3, 1, 1), "Wrong SKL import axes");
    check(skeleton_to_recording(true) * point == glm::vec4(-2, -3, -1, 1), "Mirrored wrong output axis");
    glm::mat4 attachment(1);
    attachment[2].z = .01f;
    attachment[3].z = .25f;
    const auto reversed = reversed_attachment(attachment, .25f);
    check(reversed[3].z == -.25f && reversed[2].z == -.01f, "Scaled the offset or mirrored board twice");
    check(glm::determinant(skeleton_to_recording(true) * reversed) > 0, "Board handedness changed on flip");
    route.orientations[1] = {{0,1,0}, {0,0,1}, {1,0,0}};
    pose = replay_transform(route, .5, true);
    check(glm::distance(glm::vec3(glm::transpose(pose)[0]), glm::normalize(glm::vec3(1,0,1))) < 1e-5f,
          "Orthonormalized columns instead of rows");
    route.orientations[1] = {{-1,0,0}, {0,1,0}, {0,0,-1}};
    try { (void)replay_transform(route, .5, true); }
    catch (const std::runtime_error&) { return; }
    throw std::logic_error("Singular midpoint accepted");
}
} // namespace
int main() {
    try { check_placement(); check_fractional_clock(); check_mirrored_skin(); }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
