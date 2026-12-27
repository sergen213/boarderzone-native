#include "movement.hpp"
#include "simulation_clock.hpp"
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;
void check(bool condition, const char* reason) {
    if (!condition) throw std::runtime_error(reason);
}
void steering() {
    RideInputState state;
    state.poll({true, true, true, true, false, false, false});
    check(state.horizontal == -1 && state.longitudinal == -1 && state.steering == .03f &&
          !state.push && !state.crouch, "Opposite arrows have distinct raw and filtered priorities");
    for (int i = 1; i < 17; ++i) state.poll({false, true, true, false, false, true, false});
    check(state.steering == .5f && state.trick && state.crouch, "Ordinary steering failed to saturate");
    for (int i = 0; i < 17; ++i) state.poll({true, false, false, false, false, false, true});
    check(state.steering == 0 && state.horizontal == -1 && state.jump, "Jump should suppress ordinary steering");
    for (int i = 0; i < 12; ++i) state.poll({true, false, false, false, true, false, true});
    check(state.steering == -.3f, "Jump with cant lost its restricted turn");
    for (int i = 0; i < 44; ++i) state.poll({false, true, false, false, true, false, false});
    check(state.steering == 1, "Full reversal with cant did not saturate");
    state.poll({});
    check(state.steering == .97f, "Release snapped to zero");
}
void joystick() {
    RideInputState state;
    state.poll({.cant = true, .stick = StickAxes{-16384, -8192}});
    check(state.horizontal == -.625f && state.longitudinal == .3125f && state.steering == -.25f &&
          state.push && state.crouch && state.cant && state.trick, "Joystick steering or two-button mapping");
    state.poll({.stick = StickAxes{32767, 32767}});
    check(state.steering == 1 && state.horizontal == 1 && state.longitudinal == -1 &&
          !state.push && !state.trick, "Full braking or axis saturation");
    state.poll({.jump = true, .stick = StickAxes{26213, -6553}});
    check(state.jump && !state.crouch && state.steering == 0, "Jump and forward inner thresholds");
    state.poll({.jump = true, .stick = StickAxes{-32768, -6554}});
    check(state.steering == float((-1. + .8f) * 1.1f) && state.crouch, "Joystick jump steering");
    state.poll({.right = true});
    check(state.steering == .03f && !state.joystick, "Unplug carried joystick steering into keyboard");
}
void mouse() {
    RideInputState state;
    state.poll({.cant = true, .stick = StickAxes{32767, -32768}});
    state.poll({.mouse = MouseAxes{}});
    check(state.mouse && !state.joystick && !state.steering && !state.horizontal && !state.longitudinal &&
          !state.push && !state.crouch && !state.cant && !state.trick, "Centered mouse retained joystick input");
    state.poll({.mouse = MouseAxes{563, 461}});
    check(state.steering == 51 / 512.f && !state.horizontal && !state.longitudinal,
          "Mouse gesture dead zone also filtered steering");
    state.poll({.mouse = MouseAxes{460, 564}});
    check(state.steering == -52 / 512.f && state.horizontal == state.steering && state.longitudinal == -52 / 512.f,
          "First mouse axis sample outside the dead zone or braking changed the turn");
    state.poll({.jump = true, .mouse = MouseAxes{614, 410}});
    check(state.jump && !state.steering && !state.push && !state.crouch &&
          state.horizontal == 102 / 512.f && state.longitudinal == 102 / 512.f,
          "Leading jump recentered sampled counters or crossed the inner threshold");
    state.poll({.jump = true, .mouse = MouseAxes{409, 409}});
    check(state.steering == -.00140624645f && state.push && state.crouch,
          "First charged mouse turn or forward sample");
    state.poll({.jump = true, .mouse = MouseAxes{1023, 0}});
    check(state.horizontal == 511 / 512.f && state.longitudinal == 1 && state.steering == .95765626f,
          "Mouse counter endpoint or intermediate rounding changed jump steering");
    state.poll({.mouse = MouseAxes{0, 1023}});
    check(state.steering == -1 && state.longitudinal == -511 / 512.f && !state.jump && !state.crouch,
          "Mouse release or asymmetric counter limits");
    state.poll({.right = true});
    check(state.steering == .03f && !state.mouse, "Mouse turn leaked into keyboard filtering");
    state.poll({.mouse = MouseAxes{0, 0}});
    state.poll({.stick = StickAxes{0, 0}});
    check(state.joystick && !state.mouse && !state.steering, "Joystick retained mouse mode");
}
void integration() {
    // A small component survives only if the opposite large terms cancel first.
    const RideBasis cancelling{1,-1,1, -1,1,1, 1,1,-1};
    check(ride_world_vector(cancelling, {0x1p-55f, 1, 1}) == glm::vec3(0x1p-55f, 2, 0),
          "World transform changed the original row-specific summation order");
    RideBody body{{0, 1, 2}, {8, 0, -4}, {1, 2, 3}, {0,-1,0, 1,0,0, 0,0,1}, {1,0,0, 0,2,0, 0,0,3}, .25f};
    const glm::vec3 forces[]{{-4, 2, 8}, {0, -2, 0}};
    auto speed = integrate_body(body, forces, .25f);
    check(body.momentum == glm::vec3(7, 0, -2) && speed.linear == glm::vec3(1.75, 0, -.5), "Wrong impulse");
    check(speed.acceleration == glm::vec3(-1, 0, 2), "Acceleration must exclude pre-existing momentum");
    RideBody rotated{{}, {}, {}, {0, -1, 0, 1, 0, 0, 0, 0, 1}, {1, 0, 0, 0, 1, 0, 0, 0, .5f}, .25f};
    RideVelocity hit{};
    hit.acceleration = {-2, 0, 0};
    apply_ride_impulse(rotated, hit, {4, 0, 0}, {2, 0, 0});
    check(hit.acceleration == glm::vec3(-1, 0, 0), "Impulse must accumulate onto acceleration");
    check(rotated.angular_momentum == glm::vec3(0, 0, -8) && hit.angular == glm::vec3(0, 0, -4) &&
          hit.linear == glm::vec3(1, 0, 0), "Impulse lever must use local, not world, coordinates");
    check(body.position == glm::vec3(.4375, 1, 1.875), "Position advanced with old momentum");
    check(speed.angular == glm::vec3(2, 2, 9), "Inverse inertia was not rotated into world space");
    check(body.rotation == RideBasis{-2.25f,-1,.5f, 1,-2.25f,-.5f, .5f,.5f,1}, "Angular derivative order");
    // A rounded float product would lose the offset before subtraction.
    body.momentum = {-.1f, 0, 0};
    const glm::vec3 push[]{{10,0,0}};
    integrate_body(body, push, .01f);
    check(body.momentum.x == -.0000000037252902984619140625f, "Premature rounding during impulse addition");
}
void presentation() {
    using namespace std::chrono;
    for (int fps : {30, 60, 90, 120, 144, 165, 240}) {
        SimulationClock clock;
        RideBody body{{0,0,0}, {0,0,0}, {0,0,0}, {1,0,0,0,1,0,0,0,1}, {}, .5f};
        const glm::vec3 gravity[]{gravity_force(2)};
        nanoseconds previous{};
        for (int frame = 1; frame <= fps; ++frame) {
            const auto now = 1'000'000'000ns * frame / fps;
            auto step = clock.advance(now - previous);
            previous = now;
            for (int i = 0; i < step.dispatches; ++i) integrate_body(body, gravity, .01f);
        }
        check(std::abs(body.position.y - 4.95405f) < .00001f && std::abs(body.momentum.y - 19.62f) < .00002f,
              "One second of gravity changed with frame rate");
    }
}
} // namespace
int main() {
    try { steering(); joystick(); mouse(); integration(); presentation(); }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
