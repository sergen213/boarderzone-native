#include "contact_response.hpp"

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;
constexpr RideBasis identity{1, 0, 0, 0, 1, 0, 0, 0, 1};

void check(bool condition, const char* reason) {
    if (!condition) throw std::logic_error(reason);
}

bool close(float actual, float expected, float tolerance = 1e-5f) {
    return std::abs(actual - expected) <= tolerance;
}

struct Step {
    HeightField terrain{8, 8, 1, std::vector<float>(64, 0)};
    RideBody body{{4, -.5f, 4}, {0, 100, 0}, {}, identity, identity, .02f};
    RideBody previous = body;
    RideVelocity velocity{{0, 2, 0}, {}};
    GroundControls controls{};
    ContactResponseInputs inputs{identity, 50, 1, false, {0, 1, 0}, {.5625f, .5625f, .5625f}, false};

    ContactResponse respond() {
        const auto contact = evaluate_board_contact(terrain, body, inputs.heights, velocity.linear);
        return apply_contact_response(body, velocity, previous, contact, terrain, inputs, controls);
    }
};

void grounded() {
    Step s;
    s.previous.position.y = -.52f;
    const auto hit = s.respond();
    check(hit.board_corrected && !hit.both_corrected && !hit.started_fall, "board-only correction");
    check(close(s.body.position.y, -.51f), "position blends 80 percent of the measured lift");
    check(close(s.velocity.linear.y, 1.f) && close(s.body.momentum.y, 100),
          "post-contact velocity follows displacement while momentum retains its magnitude");
    check(close(s.velocity.acceleration.y, -100, .001f),
          "jump load must see the momentum change before magnitude restoration");

    Step separating;
    separating.velocity.linear.y = -2;
    separating.body.momentum.y = -100;
    separating.previous.position.y = -.485f;
    separating.inputs.seconds = .005f;
    const auto result = separating.respond();
    check(!result.board_corrected && close(separating.velocity.linear.y, -3), "separating hit uses the split step duration");
    check(close(separating.body.position.y, -.5f), "separating contact preserves position");
}

void uneven_board() {
    Step s;
    s.inputs.heights = {.5f, .7f, .5f};
    s.previous.position.y = -.52f;
    s.respond();
    // The forward tip is raised .1; the original span has .2 rise and .84 length in Z.
    const double angle = std::atan2(.2, .84) - std::atan2(.1, .84);
    const double pitch = std::atan2(.8 * std::sin(angle), .2 + .8 * std::cos(angle));
    check(close(s.body.rotation[5], float(-std::sin(pitch))) && close(s.body.rotation[7], float(std::sin(pitch))),
          "forward uses change of span, not the absolute tip angle");
    check(close(s.velocity.angular.x, float(100 * std::sin(pitch)), .0001f), "angular rate from updated rotation");
    check(s.body.position.z < 4, "board centre offset is transformed by the new orientation");
}

void single_tip_drag() {
    Step s;
    s.inputs.heights = {.45f, .8f, .45f};
    s.velocity.linear = {0, 20, 0};
    s.respond();
    // Primary correction capped at .1; the secondary point is still below
    // the surface, so drag removes another 20 * .00175 * .7 from the span.
    const double delta = std::atan2(.35, .84) - std::atan2(.2255, .84);
    const double pitch = std::atan2(.8 * std::sin(delta), .2 + .8 * std::cos(delta));
    check(close(s.body.rotation[5], float(-std::sin(pitch))), "isolated buried tip receives the smaller drag factor");

    Step suppressed;
    suppressed.inputs = s.inputs;
    suppressed.inputs.suppress_tip_drag = true;
    suppressed.velocity.linear = {0, 20, 0};
    suppressed.respond();
    check(suppressed.body.rotation[5] > s.body.rotation[5], "suppression removes the secondary tip correction");
}

void landing() {
    Step s;
    s.inputs.was_airborne = true;
    s.body.momentum = {0, 200, 150};
    s.velocity.linear = {0, 4, 3};
    s.previous.position.z = 3.97f;
    s.respond();
    // With a 3:4:5 approach, tangential speed is 3/5 of the total speed.
    const auto p = s.body.momentum;
    check(close(std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z), 54, .0001f),
          "first contact applies the tangential speed ratio three times");
}

void falling() {
    Step s;
    s.body.rotation = s.previous.rotation = {1, 0, 0, 0, -1, 0, 0, 0, -1};
    s.body.position.y = -.5375f;
    const auto hit = s.respond();
    check(hit.started_fall && !hit.board_corrected && !hit.both_corrected, "upper-body-only correction starts a fall");
    check(close(s.body.position.y, -.5503f), "fall drag shifts the single supporting endpoint");

    // Midway between two float separations. Rounding before squaring
    // changes the fitted position and the next tick's velocity.
    Step inverted;
    inverted.body.rotation = inverted.previous.rotation = {1, 0, 0, 0, -1, 0, 0, 0, -1};
    inverted.body.position.y = -.5375f;
    inverted.inputs.heights.fill(.55763954f);
    inverted.respond();
    check(inverted.body.position.y == -.55030006f, "upper support lost the rounded squared separation");
}

void flight() {
    Step s;
    s.inputs.heights.fill(.2f);
    s.inputs.airborne_target = {0, 0, 1};
    s.body.angular_momentum = {0, 90, 120};
    limit_ride_angular_momentum(s.body, s.inputs.mass);
    check(close(s.body.angular_momentum.y, 60) && close(s.body.angular_momentum.z, 80), "twice-mass angular limit");
    s.respond();
    check(close(s.body.angular_momentum.x, .025f) && close(s.body.angular_momentum.y, 59.4f),
          "airborne correction uses down cross target and retains 99 percent");
    check(s.body.rotation == identity && s.body.position == s.previous.position, "flight leaves integrated pose intact");
    s.controls.halfpipe = true;
    s.body.angular_momentum = {};
    s.respond();
    check(close(s.body.angular_momentum.x, .1875f), "halfpipe uses stronger airborne correction");
    s.controls.state = 6;
    s.controls.second_offset = -.051f;
    s.body.angular_momentum = {0, 1, 0};
    s.respond();
    check(s.body.angular_momentum == glm::vec3(0, 1, 0), "unbalanced state 6 skips airborne damping");
}

void final_rotation() {
    RideBasis rotation{3, 4, 0, 1, 2, 0, 2, 3, -2};
    finalize_ride_rotation(rotation);
    check(close(rotation[0], .6f) && close(rotation[1], .8f) && close(rotation[3], -.8f) && close(rotation[4], .6f),
          "final normalization operates on rows");
    check(close(rotation[6], 0) && close(rotation[7], 0) && close(rotation[8], -1),
          "third row keeps its orientation rather than using a cross product");
}
} // namespace

int main() try {
    grounded();
    uneven_board();
    single_tip_drag();
    landing();
    falling();
    flight();
    final_rotation();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
