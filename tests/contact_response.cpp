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
    check(!hit.landing_velocity_change, "continued contact must not repeat the landing reaction");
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

    // Rounding the normalized span difference to float before squaring
    // crosses the 5e-6 cutoff and gives this rider a spurious pitch.
    Step level;
    level.body.position.z = level.previous.position.z = 64;
    level.inputs.heights = {.5f, .50167668f, .5f};
    level.velocity.linear.y = 11.202454f;
    level.respond();
    check(level.body.rotation == identity, "small change of span must leave forward alone");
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

    Step sticky;
    sticky.inputs = s.inputs;
    sticky.inputs.friction_factor = 2;
    sticky.velocity.linear.y = 20;
    sticky.respond();
    // Cap at .0025 before the isolated-tip factor: .35 - .1 - 20 * .0025 * .7.
    const double capped_delta = std::atan2(.35, .84) - std::atan2(.215, .84);
    const double capped_pitch = std::atan2(.8 * std::sin(capped_delta), .2 + .8 * std::cos(capped_delta));
    check(close(sticky.body.rotation[5], float(-std::sin(capped_pitch))), "tip reduction must follow the material cap");

    // The extra point on the rear tip sits .21 above the board. Exactly
    // touching the snow does not count as buried.
    const auto rear_pitch = [](float height, bool suppress) {
        Step rear;
        rear.inputs.heights = {.45f, .45f, height};
        rear.inputs.suppress_tip_drag = suppress;
        rear.velocity.linear.y = 20;
        rear.respond();
        return rear.body.rotation[5];
    };
    check(rear_pitch(.71f, false) == rear_pitch(.71f, true) &&
          rear_pitch(.7100001f, false) > rear_pitch(.7100001f, true), "rear-tip drag starts strictly below the snow");
}

void bank_steering() {
    const auto lean = [](float velocity, float steering) {
        Step s;
        for (int i = 0; i < 64; ++i) s.terrain.heights[i] = float(i % 8 - 3) * .25f;
        s.velocity.linear.z = velocity;
        s.controls.steering = steering;
        s.respond();
        return s.body.rotation[1];
    };
    const auto forward = lean(3, 1);
    check(forward < 0 && lean(0, 1) == forward && lean(-3, -1) == forward && lean(-3, 1) == 0,
          "only positive lateral travel reverses the steering blend on a bank");
}

void landing() {
    Step s;
    s.inputs.was_airborne = true;
    s.body.momentum = {0, 200, 150};
    s.velocity.linear = {0, 4, 3};
    s.previous.position.z = 3.97f;
    const auto hit = s.respond();
    // With a 3:4:5 approach, tangential speed is 3/5 of the total speed.
    const auto p = s.body.momentum;
    check(close(std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z), 54, .0001f),
          "first contact applies the tangential speed ratio three times");
    // The first loss is (0,-80,-60), weighted to (0,-80,-42). Only
    // forward is projected onto the ground, so the alignment is still .6.
    check(hit.landing_velocity_change && close(hit.landing_velocity_change->y, -2.1505375f) &&
          close(hit.landing_velocity_change->z, -1.1290323f), "landing must rate the signed initial loss");

    Step sideways;
    sideways.inputs.was_airborne = true;
    sideways.body.rotation = sideways.previous.rotation = {0,0,1, 0,1,0, -1,0,0};
    sideways.inputs.heights[1] = .7f;
    sideways.velocity.linear = {0, 4, 3};
    sideways.body.momentum = {0, 200, 150};
    const auto lateral = sideways.respond().landing_velocity_change;
    check(lateral && close(lateral->x, 1.4f) && close(lateral->y, -2.6666665f) && close(lateral->z, 0),
          "side landing uses full lateral gain and the incoming, not the fitted, orientation");

    Step grazing;
    grazing.inputs.was_airborne = true;
    grazing.velocity.linear = {0, 0, 3};
    grazing.body.momentum = {0, 0, 150};
    check(grazing.respond().landing_velocity_change == glm::vec3(0),
          "first contact with no loss is still a landing");

    Step vertical;
    vertical.inputs.was_airborne = true;
    vertical.velocity.linear = {0, .02f, 0};
    vertical.body.momentum = {0, 1, 0};
    const auto soft = vertical.respond().landing_velocity_change;
    check(soft && close(soft->y, -1.f / 60), "zero tangential speed substitutes .01 before clamping the ratio");
}

void falling() {
    Step s;
    s.body.rotation = s.previous.rotation = {1, 0, 0, 0, -1, 0, 0, 0, -1};
    s.body.position.y = -.5375f;
    const auto hit = s.respond();
    check(hit.started_fall && !hit.board_corrected && !hit.both_corrected, "upper-body-only correction starts a fall");
    check(close(s.body.position.y, -.5503f), "fall drag shifts the single supporting endpoint");

    Step sticky;
    sticky.body.rotation = sticky.previous.rotation = s.previous.rotation;
    sticky.body.position.y = -.5375f;
    sticky.inputs.friction_factor = 2;
    sticky.inputs.suppress_tip_drag = true;
    sticky.respond();
    // The corrected upper support moves another 2 * .0025 before fitting.
    check(close(sticky.body.position.y, -.5515f), "fall drag uses the full cap even with tip drag suppressed");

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
    bank_steering();
    landing();
    falling();
    flight();
    final_rotation();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
