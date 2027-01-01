#include "installation.hpp"
#include "render/renderer.h"
#include "rider_coating.hpp"
#include "snow_contact.hpp"

#include <algorithm>
#include <cmath>
#include <glm/geometric.hpp>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;
using glm::vec3;

void check(bool condition, const char* reason) {
    if (!condition) throw std::logic_error(reason);
}

constexpr unsigned torso = unsigned(BodyPart::torso), head = unsigned(BodyPart::head),
                   left_shin = unsigned(BodyPart::left_shin), right_shin = unsigned(BodyPart::right_shin);
enum Side : unsigned { axis_end, axis_start, across_right, across_left, front, back };

// Flat snow at world height zero (+Y down).
const HeightField flat{8, 8, 16.f, std::vector<float>(81, 0.f)};

SnowCover loose_cover() {
    SnowCover cover;
    cover.softness.fill(1.f);
    return cover;
}
const SnowCover powder = loose_cover();

// A rider standing at (64, 0, 64), facing +Z, travelling along +X.
BodyCapsules standing(float x = 64.f, float lift = 0.f) {
    const auto capsule = [&](vec3 from, vec3 to, float radius) {
        const vec3 base(x, -lift, 64.f);
        return BodyCapsule{base + from, base + to, radius};
    };
    BodyCapsules body;
    const auto set = [&](BodyPart part, BodyCapsule value) { body[unsigned(part)] = value; };
    set(BodyPart::torso, capsule({0, -1.f, 0}, {0, -1.5f, 0}, .17f));
    set(BodyPart::head, capsule({0, -1.55f, 0}, {0, -1.75f, 0}, .12f));
    for (const float side : {-1.f, 1.f}) {
        const bool left = side < 0;
        set(left ? BodyPart::left_upper_arm : BodyPart::right_upper_arm,
            capsule({side * .2f, -1.45f, 0}, {side * .4f, -1.2f, 0}, .07f));
        set(left ? BodyPart::left_forearm : BodyPart::right_forearm,
            capsule({side * .4f, -1.2f, 0}, {side * .55f, -1.f, .1f}, .06f));
        set(left ? BodyPart::left_thigh : BodyPart::right_thigh,
            capsule({side * .12f, -1.f, 0}, {side * .25f, -.55f, .1f}, .1f));
        set(left ? BodyPart::left_shin : BodyPart::right_shin,
            capsule({side * .25f, -.55f, .1f}, {side * .3f, -.12f, 0}, .08f));
    }
    return body;
}

// The same rider on their back, head toward +X.
BodyCapsules lying() {
    auto body = standing();
    for (auto& c : body)
        for (vec3* p : {&c.from, &c.to}) {
            const vec3 local = *p - vec3(64.f, 0.f, 64.f);
            *p = vec3(64.f - local.y, local.z - c.radius * .5f, 64.f + local.x);
        }
    return body;
}

RiderBodyTick still(const BodyCapsules& body) { return {body, body, true}; }

void frames_follow_the_body() {
    const auto frames = body_frames(standing());
    check(frames[torso].axis.y < -.99f && frames[torso].across.x > .99f, "torso frame is up and right");
    for (const auto& frame : frames) {
        check(std::abs(glm::dot(frame.axis, frame.across)) < 1e-4f && std::abs(glm::length(frame.across) - 1) < 1e-4f,
              "part frames are orthonormal");
    }
    // Turning the whole rider turns every side with it.
    auto turned = standing();
    for (auto& c : turned)
        for (vec3* p : {&c.from, &c.to}) *p = vec3(-p->z, p->y, p->x);
    const auto rotated = body_frames(turned);
    for (unsigned i = 0; i < body_parts; ++i)
        check(glm::distance(rotated[i].front, vec3(-frames[i].front.z, frames[i].front.y, frames[i].front.x)) < 1e-4f,
              "frames do not depend on the heading");
}

void snowfall_settles_on_a_resting_rider() {
    RiderCoating rest;
    for (int i = 0; i < 300; ++i) rest.step(still(standing()), {}, flat, powder, 1.f);
    const float early = rest.coat()[head][axis_end];
    for (int i = 0; i < 700; ++i) rest.step(still(standing()), {}, flat, powder, 1.f);
    const auto& coat = rest.coat();
    check(early > 0.f && coat[head][axis_end] > 2.f * early, "snow keeps settling on the head at rest");
    check(coat[head][front] == 0.f && coat[torso][front] == 0.f, "upright fronts stay clear of falling snow");
}

void clean_riders_stay_clean() {
    SnowCover bare;
    bare.softness.fill(0.f);
    RiderCoating standing_dry, riding_bare;
    for (int i = 1; i <= 500; ++i) {
        standing_dry.step(still(standing()), {}, flat, powder, 0.f);
        const float x = 64.f + .3f * (i % 100);
        riding_bare.step({standing(x), standing(x - .3f), true}, {}, flat, bare, 0.f);
    }
    check(standing_dry.coat() == RiderCoat{}, "no snowfall leaves a standing rider clean");
    check(riding_bare.coat() == RiderCoat{}, "riding over bare ground throws nothing");
}

void speed_sheds_faster() {
    BodyImprints imprints;
    const auto body = lying();
    imprints.add({.part = BodyPart::torso, .from_a = body[torso].from, .from_b = body[torso].to,
                  .to_a = body[torso].from, .to_b = body[torso].to, .velocity = {}, .up = {0, -1, 0},
                  .half_width = .15f, .depth = .08f, .impact = 0});
    RiderCoating caked;
    for (int i = 0; i < 100; ++i) caked.step(still(body), imprints.all(), flat, powder, 0.f);
    RiderCoating resting = caked, riding = caked;
    for (int i = 1; i <= 1000; ++i) {
        resting.step(still(standing()), {}, flat, powder, 0.f);
        const float x = 64.f + .3f * (i % 100);
        riding.step({standing(x, 3.f), standing(x - .3f, 3.f), true}, {}, flat, powder, 0.f);
    }
    check(riding.coat()[torso][back] < .7f * resting.coat()[torso][back], "speed blows the snow off");

    RiderCoating after = caked;
    for (int i = 1; i <= 350; ++i) {
        const float x = 64.f + .25f * (i % 100);
        after.step({standing(x, 3.f), standing(x - .25f, 3.f), true}, {}, flat, powder, 0.f);
    }
    check(caked.coat()[torso][back] > .9f && after.coat()[torso][back] < .35f,
          "some seconds of riding leave only a dusting of a caking");
}

void spray_dusts_the_shins_and_speed_shakes_it_off() {
    RiderCoating ride;
    // 12 m/s along +X on powder.
    for (int i = 1; i <= 800; ++i)
        ride.step({standing(64.f + .12f * (i % 100)), standing(64.f + .12f * (i % 100 - 1)), true}, {}, flat, powder, 0.f);
    const auto& coat = ride.coat();
    check(coat[left_shin][across_left] > .15f, "spray dusts the trailing side of the shins");
    check(coat[left_shin][across_left] > 3.f * coat[left_shin][across_right], "the leading side stays clearer");
    check(coat[left_shin][across_left] > coat[torso][across_left] && coat[torso][across_left] > .05f,
          "the back catches some spray, the shins more");
    const float caked = coat[left_shin][across_left];
    // 30 m/s through the air.
    for (int i = 1; i <= 800; ++i)
        ride.step({standing(64.f + .3f * (i % 100), 3.f), standing(64.f + .3f * (i % 100 - 1), 3.f), true}, {}, flat,
                  powder, 0.f);
    check(ride.coat()[left_shin][across_left] < .5f * caked, "airborne speed clears the snow again");
}

void lying_cakes_the_side_that_touched_and_landing_shakes() {
    RiderCoating crash;
    const auto body = lying();
    BodyImprints imprints;
    imprints.add({.part = BodyPart::torso, .from_a = body[torso].from, .from_b = body[torso].to,
                  .to_a = body[torso].from, .to_b = body[torso].to, .velocity = {}, .up = {0, -1, 0},
                  .half_width = .15f, .depth = .08f, .impact = 0.f});
    BodyImprints strike;
    auto hit = imprints.all()[0];
    hit.impact = 3.f;
    strike.add(hit);
    crash.step(still(body), strike.all(), flat, powder, 0.f);
    for (int i = 0; i < 49; ++i) crash.step(still(body), imprints.all(), flat, powder, 0.f);
    const auto coat = crash.coat();
    check(coat[torso][back] > .8f, "the back that lies in the snow is caked");
    check(coat[torso][front] > .1f && coat[torso][front] < .5f && coat[head][front] > .1f,
          "the strike throws a dusting over the rest of the body");

    // Get up, then jump and land hard: snow falls off.
    RiderCoating jumper = crash;
    for (int i = 0; i < 5; ++i) jumper.step(still(standing()), {}, flat, powder, 0.f);
    const float before = jumper.coat()[torso][back];
    check(before > .7f, "standing up keeps the snow on the same side");
    jumper.step({standing(64.f, 2.f), standing(64.f, 2.f), true}, {}, flat, powder, 0.f);
    jumper.step({standing(64.f, 1.f), standing(64.f, 1.08f), true}, {}, flat, powder, 0.f);
    jumper.step({standing(), standing(64.f, .08f), true}, {}, flat, powder, 0.f);
    check(jumper.coat()[torso][back] < .7f * before, "a hard landing shakes much of it off");

    crash.step({body, body, false}, {}, flat, powder, 0.f);
    check(crash.coat() == RiderCoat{}, "a respawn starts clean");

    // With the shoulders swapped the other side faces the snow, and is caked.
    auto prone = body;
    for (auto& c : prone)
        for (vec3* p : {&c.from, &c.to}) p->z = 128.f - p->z;
    check(body_frames(prone)[torso].front.y > .9f, "the front now faces down");
    RiderCoating face_down;
    for (int i = 0; i < 50; ++i) face_down.step(still(prone), imprints.all(), flat, powder, 0.f);
    check(face_down.coat()[torso][front] > .7f && face_down.coat()[torso][back] < .1f,
          "the caked side is the one the imprint touched");
}

void replay_seek_equals_play() {
    const auto pose = [](std::size_t tick) {
        std::pair<RiderBodyTick, BodyImprints> result;
        const bool down = tick > 100 && tick < 220;
        const float x = 64.f + .05f * float(tick % 200);
        const auto body = down ? lying() : standing(x, tick % 300 > 250 ? 1.f : 0.f);
        result.first = {body, down ? body : standing(x - .05f, tick % 300 > 250 ? 1.f : 0.f), tick != 0};
        if (down)
            result.second.add({.part = BodyPart::head, .from_a = body[head].from, .from_b = body[head].to,
                               .to_a = body[head].from, .to_b = body[head].to, .velocity = {}, .up = {0, -1, 0},
                               .half_width = .1f, .depth = .05f, .impact = 0.f});
        return result;
    };
    RiderCoating played;
    for (std::size_t i = 0; i < 700; ++i) {
        const auto [body, imprints] = pose(i);
        played.step(body, imprints.all(), flat, powder, .5f);
    }
    RiderCoatingReplay replay;
    unsigned posed = 0;
    const auto counted = [&](std::size_t tick) { return ++posed, pose(tick); };
    check(replay.sample(700, flat, powder, .5f, counted).coat() == played.coat(), "replay matches live steps");
    const auto early = replay.sample(300, flat, powder, .5f, counted).coat();
    replay.sample(40, flat, powder, .5f, counted);
    check(replay.sample(700, flat, powder, .5f, counted).coat() == played.coat(), "seeking returns the same snow");
    check(replay.sample(300, flat, powder, .5f, counted).coat() == early, "a rewind equals the first visit");
    check(posed == 700, "each recorded tick is posed once");
}

void contact_light_only_for_low_bodies() {
    check(!body_occluder(still(standing()), flat), "a standing rider adds no contact light");
    const auto shade = body_occluder(still(lying()), flat);
    check(shade.has_value(), "a lying rider shades the snow");
    check(shade->along.w > .6f && shade->across.w < shade->along.w, "the shade follows the length of the body");
    check(std::abs(shade->along.x) > .9f && shade->center.y <= 1e-3f && shade->center.y > -.2f,
          "the shade lies under the body, along it");
}
} // namespace

int main() {
    try {
        frames_follow_the_body();
        snowfall_settles_on_a_resting_rider();
        clean_riders_stay_clean();
        speed_sheds_faster();
        spray_dusts_the_shins_and_speed_shakes_it_off();
        lying_cakes_the_side_that_touched_and_landing_shakes();
        replay_seek_equals_play();
        contact_light_only_for_low_bodies();
        std::cout << "rider coating: ok\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
