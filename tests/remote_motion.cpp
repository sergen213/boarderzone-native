#include "remote_motion.hpp"
#include <cmath>
#include <stdexcept>

namespace {
using namespace boarder;

void check(bool condition, const char* reason) {
    if (!condition) throw std::runtime_error(reason);
}

bool near(glm::vec3 actual, glm::vec3 expected) {
    for (int axis = 0; axis < 3; ++axis)
        if (!(std::abs(actual[axis] - expected[axis]) < .00001f)) return false;
    return true;
}

void sample_order() {
    RemoteMotion motion{};
    const glm::vec3 start{2, -4, 8}, end{3, -4.5f, 8.25f};
    motion.receive(100, start);
    motion.receive(100, end);
    motion.receive(99, end);
    motion.step();
    check(!motion.ready() && motion.position() == start && motion.velocity() == glm::vec3(0),
          "A stale or repeated tick supplied a second sample");

    motion.receive(105, end);
    check(motion.ready() && motion.position() == end && motion.velocity() == glm::vec3(0),
          "Receive should copy the pose but not advance the velocity filter");
    motion.step();
    check(motion.weight() == .2f && near(motion.position(), {2.2f, -4.1f, 8.05f}),
          "First paired step did not use the older tick plus one");
    check(near(motion.velocity(), {2, -1, .5f}), "Expected a tenth of the 100 Hz estimate");
    motion.receive(105, start);
    motion.receive(102, start);
    motion.step();
    check(std::abs(motion.weight() - .40200043f) < .0000001f && near(motion.velocity(), {3.8f, -1.9f, .95f}),
          "Missing samples should preserve the estimate and advance the corrected clock");

    motion.receive(110, end);
    motion.step();
    check(motion.weight() < 0 && near(motion.velocity(), {3.42f, -1.71f, .855f}),
          "New sample reset the clock or failed to decay the filtered velocity");
}

void zero_tick_and_reset() {
    RemoteMotion motion{};
    motion.receive(0, {1, 0, 0});
    motion.receive(4, {2, 0, 0});
    motion.step();
    check(motion.weight() == 0 && motion.position().x == 1 && motion.velocity().x == 2.5f,
          "Clock at tick zero should correct without incrementing");
    motion.step();
    check(std::abs(motion.weight() - .2525f) < .0000001f, "Clock stuck at tick zero");
    motion = {};
    motion.receive(0, {5, 0, 0});
    motion.step();
    check(!motion.ready() && motion.position().x == 5 && motion.velocity() == glm::vec3(0),
          "Reset retained a previous sample or velocity");
}

void limits() {
    RemoteMotion motion{};
    motion.receive(10, {0, 0, 0});
    motion.receive(12, {3, 0, -4});
    motion.step();
    check(near(motion.velocity(), {2.502f, 0, -3.336f}), "Speed limit must preserve direction before filtering");
    for (int i = 0; i < 60; ++i) motion.step();
    check(motion.weight() == 15 && motion.position() == glm::vec3(45, 0, -60),
          "Forward extrapolation must stop 30 ticks from the older sample, independent of speed limiting");

    motion.receive(150, {10, 0, 0});
    motion.receive(155, {11, 0, 0});
    motion.step();
    check(motion.weight() == -6 && motion.position() == glm::vec3(4, 0, 0),
          "Late clock must extrapolate backward by at most 30 ticks");
}
} // namespace

int main() {
    sample_order();
    zero_tick_and_reset();
    limits();
}
