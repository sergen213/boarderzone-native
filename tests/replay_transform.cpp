#include "replay_transform.hpp"
#include "replay_clock.hpp"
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
void check_interactive_playback() {
    using namespace std::chrono_literals;
    ReplayPlayback clock(3, false, 1);
    clock.change_speed(false);
    clock.change_speed(false);
    check(clock.speed == float(2.f / 3.f * (2.f / 3.f)), "Playback skipped an intermediate slow rate");
    clock.change_speed(false);
    clock.change_speed(false);
    clock.advance(100ms, 10);
    check(clock.sample == 3 && clock.speed == 0, "Playback reversed without stopping");
    clock.change_speed(false);
    clock.change_speed(false);
    check(clock.speed == -.4444f, "Playback missed the special reverse speed");
    clock.advance(25ms, 10);
    const TrackPoint path[] = {{0,0,0}, {1,0,0}, {2,0,0}, {3,0,0}};
    check(std::abs(position_at(path, clock.sample).x - 1.889f) < 1e-6f,
          "Rewinding skipped the interpolated display position");
    clock.advance(50ms, 10);
    check(clock.sample == 0 && clock.speed == 0, "Rewind wrapped at the beginning");
    clock.change_speed(true);
    clock.change_speed(true);
    check(clock.speed == .4444f, "Rewind left a stale reverse speed at the start");

    ReplayPlayback reverse(1, false, -1);
    reverse.advance(10ms, 10);
    check(reverse.sample == 0 && reverse.speed == -1, "Rewind stopped before crossing the start");
    reverse.advance(10ms, 10);
    reverse.toggle_pause(10);
    reverse.advance(10ms, 10);
    check(reverse.sample == 1 && reverse.speed == 1, "Space did not resume after crossing the start");
    reverse.toggle_pause(10);
    reverse.advance(30ms, 10);
    check(reverse.sample == 1, "Paused playback accumulated skipped ticks");

    ReplayPlayback skipped(10000, false, .1);
    skipped.advance(30ms, 11000);
    check(skipped.sample == 10000.298828125, "Skipped frames rounded only the final replay clock");
    skipped.advance(7ms, 11000);
    skipped.seek(500);
    skipped.advance(5ms, 11000);
    check(skipped.sample == 500.05, "A seek retained a fractional tick from the old position");

    ReplayPlayback fast(1, false, 6);
    fast.change_speed(true);
    fast.change_speed(true);
    fast.advance(20ms, 18);
    check(fast.speed == 9 && fast.sample == 18 && fast.paused, "Forward threshold or last-frame hold changed");
    fast.toggle_pause(18);
    fast.advance(10ms, 18);
    check(fast.sample == 9, "Restart retained the last playback cursor");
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
    const auto classic = [&route](double sample) {
        return replay_transform(route, replay_pair(route.points.size(), sample), false);
    };
    check(position_at(route.points, .17).x == expected && classic(.17)[3].x == expected,
          "Replay placement rounded a product before adding");
    route.points[3].y = 1;
    check(classic(2.1)[3].y == 0x1.99998p-4f,
          "Replay fraction was rounded after subtracting the tick index");

    // One third rounds up in the stored cursor. Rounding its complement
    // separately would double the residual just as the rider changes edges.
    constexpr float angles[]{-.25f, .5f};
    check(replay_cant_at(angles, 1. / 3) == 0x1p-27f, "Replay cant used the position weights");
    check(replay_cant_at({}, 0) == 0 && replay_cant_at(angles, -1) == -.25f && replay_cant_at(angles, 2) == .5f,
          "Replay cant extrapolated or read outside the recording");

    // Smooth Rider keeps an exact named basis even if the timestamp reached
    // the viewer through binary32 seconds.
    route.orientations[16] = {{0, 0, -1}, {0, 1, 0}, {1, 0, 0}};
    const auto named = named_pair(route.points.size(), double(.15f) * 100);
    check(glm::mat3(replay_transform(route, named, true)) == route.orientations[15] &&
          glm::mat3(classic(15.001)) == route.orientations[16],
          "Replay heading crossed the named or fractional tick boundary early");
}
void check_replay_readout() {
    using namespace std::chrono_literals;
    Trajectory route;
    route.points = {{0,0,0}, {.1f,0,0}, {.1f,0,2}, {.1f,0,3}};
    const auto speed_digits = [&](double sample) {
        return std::floor(replay_readout(route, sample).speed_kmh.value_or(-1));
    };
    ReplayPlayback cursor(2, false, -1);
    cursor.advance(10ms, 3);
    check(speed_digits(cursor.sample) == 35, "Rewind changed the signed speed or skipped the odd-tick pair");
    cursor.seek(1);
    check(speed_digits(cursor.sample) == 35 && speed_digits(1.25) == 719,
          "Seek used the wrong pair or skipped the float velocity stores");
    check(speed_digits(3) == 359, "An odd final tick lost its valid preceding segment");
    route.points.push_back({.1f,0,4});
    check(!replay_readout(route, 4).speed_kmh, "Final even tick read an undeclared following record");

    Trajectory timed;
    timed.points.resize(100);
    timed.markers = {8, 21, 93};
    check(replay_readout(timed, 5).elapsed_ticks == 0 && replay_readout(timed, 21).elapsed_ticks == 13 &&
          replay_readout(timed, 99).elapsed_ticks == 85, "Intro or runout counted against the split clock");
    check(replay_readout(timed, 34).displayed_centiseconds() == 25,
          "Marked clock did not reload the original single-precision time");
    cursor.seek(34.75);
    const auto fractional = replay_readout(timed, cursor.sample);
    check(fractional.elapsed_ticks == 26.75 && fractional.displayed_centiseconds() == 26,
          "Fractional seek was truncated before converting marker-relative time");
    timed.markers = {0, 0, 0};
    check(replay_readout(timed, 34.75).elapsed_ticks == 34.75, "Unset finish marker capped playback");
    timed.markers = {93};
    check(marker_ticks({}, 72) == 0 && marker_ticks(timed.markers, 95) == 0,
          "An unmarked or single-marker review substituted file time");
    const std::uint32_t split[] = {8, 34}, incomplete[] = {8, 0};
    check(marker_ticks(split, 6) == 0 && marker_ticks(split, 33.75f) == 25.75 &&
          marker_ticks(split, 98) == 26 && marker_ticks(incomplete, 98) == 90,
          "Review lost the fractional cursor or used an absent finish as a cap");
    const auto file_time = replay_readout(timed, 26.75);
    check(!file_time.marked_clock && file_time.elapsed_ticks == 26 && file_time.displayed_centiseconds() == 26,
          "A guide did not retain whole-tick file time");
}

void check_held_ghost_geometry() {
    // An early end in a long secondary recording keeps the fractional
    // cursor near its start, but evaluates the two records at the tail.
    constexpr std::size_t tail = 16385;
    constexpr float cursor = 0x1.0048p+0f;
    const ReplayPair held{tail, tail + 1, float(double(cursor) - double(tail))};
    Trajectory route;
    route.points.resize(tail + 2);
    route.orientations.resize(route.points.size(), glm::mat3(1));
    route.points[tail] = {4096.f, 0.f, 0.f};
    route.points[tail + 1] = {4096.0625f, 0.f, 0.f};

    check(ghost_geometry_position(route.points, held, cursor).x == 3068.f,
          "A secondary ghost's world position used the rounded draw weight or clamped to the endpoint");
    check(replay_transform(route, held, false)[3].x == 3076.f,
          "The displayed secondary ghost substituted the independent Geometry blend");
}

void check_placement() {
    check(std::floor(live_speed_kmh({0, 0, -3.5f})) == 12, "Goofy launch showed a negative speed");
    check(std::floor(live_speed_kmh({-2, 2, -4})) == 17, "Live speed omitted vertical or sideways motion");
    Trajectory route;
    route.points = {{10, -20, 30}, {12, -22, 34}, {14, -23, 36}};
    route.orientations = {glm::mat3(1), {{0, 0, -1}, {0, 1, 0}, {1, 0, 0}}, {{0,1,0}, {0,0,1}, {1,0,0}}};
    const auto classic = [&route](double sample) {
        return replay_transform(route, replay_pair(route.points.size(), sample), false);
    };
    const auto smooth = [&route](double sample) {
        return replay_transform(route, named_pair(route.points.size(), sample), true);
    };
    const auto fractional = classic(.25);
    check(glm::mat3(fractional) == route.orientations[1] && fractional[3] == glm::vec4(10.5, -20.5, 31, 1),
          "Classic heading blended when only the position should");
    const auto even = classic(0);
    check(glm::mat3(even) == route.orientations[1] && even[3] == glm::vec4(10, -20, 30, 1),
          "Zero fraction used the position record's basis");
    const auto odd = classic(1);
    check(glm::mat3(odd) == route.orientations[1] && odd[3] == glm::vec4(12, -22, 34, 1),
          "Unit fraction skipped the destination or used the previous position");
    check(glm::mat3(smooth(0)) == route.orientations[0], "Smooth Rider lost its exact named basis");
    auto pose = smooth(.25);
    check(pose[3] == glm::vec4(10.5, -20.5, 31, 1), "Wrong sub-tick position");
    const auto facing = glm::vec3(pose[2]);
    check(glm::distance(facing, glm::normalize(glm::vec3(1, 0, 3))) < 1e-5f, "Board heading transposed");
    // For squared length .625, the HTL reciprocal estimate and refinement
    // round the X component one float above division by a rounded sqrt.
    check(pose[0].x == 0x1.e5b9d2p-1f, "Smoothed heading rounded the row length before normalization");
    check(std::abs(glm::determinant(glm::mat3(pose)) - 1) < 1e-5f, "Blending shrank the rider");
    const auto final = classic(3);
    check(classic(-1)[3].x == 10 && final[3] == glm::vec4(14, -23, 36, 1) &&
          glm::mat3(final) == route.orientations[2] && smooth(3)[3].z == 36,
          "Sample extrapolated past a declared endpoint");
    Trajectory singleton;
    singleton.points = {{1, -2, 3}};
    singleton.orientations = {route.orientations[2]};
    const auto only = replay_transform(singleton, replay_pair(1, .5), false);
    check(only[3] == glm::vec4(1, -2, 3, 1) && glm::mat3(only) == singleton.orientations[0],
          "Single-record playback read a successor");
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
    pose = smooth(.5);
    check(glm::distance(glm::vec3(glm::transpose(pose)[0]), glm::normalize(glm::vec3(1,0,1))) < 1e-5f,
          "Orthonormalized columns instead of rows");
    route.orientations[1] = {{-1,0,0}, {0,1,0}, {0,0,-1}};
    try { (void)smooth(.5); }
    catch (const std::runtime_error&) { return; }
    throw std::logic_error("Singular midpoint accepted");
}
} // namespace
int main() {
    try {
        check_placement();
        check_held_ghost_geometry();
        check_fractional_clock();
        check_interactive_playback();
        check_replay_readout();
        check_mirrored_skin();
    }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
