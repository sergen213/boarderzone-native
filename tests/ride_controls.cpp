#include "ride_controls.hpp"
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;
void check(bool ok, const char* message) { if (!ok) throw std::logic_error(message); }

void squat_threshold() {
    constexpr RideControlTuning tuning{0.25f, 8};
    RideInputState keys;
    const RideActions left_forward{true, false, true, false, false, false, false};
    for (int i = 0; i < 17; ++i) keys.poll(left_forward);
    const auto limit = ride_controls(tuning, keys, 8, 1);
    check(!limit.squatting && limit.steering == -0.5f && limit.cant_angle == -0.25f,
          "Squatted at equality or required Cant for a nonzero angle");
    const auto above = ride_controls(tuning, keys, std::nextafter(8.f, 9.f), 1);
    check(above.squatting && above.steering == -0.125f && above.cant_angle == -0.0625f,
          "Did not apply configured squat factor before computing cant");
    keys.crouch = false;
    check(ride_controls(tuning, keys, 20, 1).squatting, "Used input +05 instead of +04 for squat");
    keys.poll({true, false, true, true, false, false, false});
    check(!ride_controls(tuning, keys, 20, 1).squatting, "Squat survived backward precedence");
}

void state_and_override() {
    constexpr RideControlTuning tuning{0.4f, 12};
    RideInputState keys;
    keys.poll({false, true, true, false, true, false, true});
    const auto press = ride_controls(tuning, keys, 20, 1);
    check(press.squatting && press.steering == 0.012f && press.cant_angle == 0.006f,
          "Jump press suppressed squat before the state transition");
    const auto charging = ride_controls(tuning, keys, 20, 3);
    check(!charging.squatting && charging.steering == 0.03f && charging.cant_angle == 0.015f,
          "Charge state retained squat or changed the keyboard ramp");
    const auto runout = keys.finish_turn();
    const auto turn = ride_controls(tuning, runout, 20, 1);
    check(!turn.squatting && turn.steering == -1 && turn.cant_angle == -.5f,
          "Finish turn did not replace keyboard steering and disable squat");
    check(!runout.jump && !runout.cant && !runout.crouch && runout.longitudinal == 1 && runout.horizontal == 1,
          "Runout accepted a new jump, brake or push, or lost the pitch axes");
    keys.poll({});
    check(keys.steering == 0, "Finish turn contaminated the keyboard ramp");
}
} // namespace

int main() {
    try { squat_threshold(); state_and_override(); }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
