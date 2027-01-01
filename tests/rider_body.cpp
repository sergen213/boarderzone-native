#include "board_config.hpp"
#include "body_pose.hpp"
#include "installation.hpp"
#include "pose.hpp"
#include "replay_clock.hpp"
#include "replay_transform.hpp"
#include "rider_body.hpp"
#include "roster_items.hpp"
#include "snow_contact.hpp"
#include "trajectory.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <glm/geometric.hpp>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace boarder;
void check(bool ok, const std::string& error) { if (!ok) throw std::runtime_error(error); }

// Flat ground at y = 0, loose snow up to y = -loose_snow_depth (+Y is down).
struct Flat {
    HeightField grid{64, 64, 1.f, std::vector<float>(64 * 64, 0.f)};
    SnowCover cover;
    Flat() { cover.softness.fill(1.f); }
};
constexpr float top = -loose_snow_depth;

RiderBodyTick body_with(BodyPart part, BodyCapsule before, BodyCapsule now, bool continuous = true) {
    RiderBodyTick body;
    body.before[unsigned(part)] = before;
    body.now[unsigned(part)] = now;
    body.continuous = continuous;
    return body;
}

std::size_t touches(const RiderBodyTick& body, const Flat& flat) {
    return body_imprints(body, flat.grid, flat.cover).all().size();
}

void imprints() {
    const Flat flat;
    // A board .3 m wide and 1.4 m long, running along Z under the ankle.
    const DeckOutline deck{{10.3f, -.02f, 10}, {.15f, 0, 0}, {0, 0, .7f}};
    const auto on_deck = [&](BodyPart part, const BodyCapsule& capsule) {
        auto body = body_with(part, capsule, capsule);
        body.deck = deck;
        return body;
    };
    // A shin standing on the deck: its ankle end is inside the loose snow,
    // but the board carries it.
    const BodyCapsule shin{{10.2f, -.55f, 10}, {10.25f, -.12f, 10}, .07f};
    check(!touches(on_deck(BodyPart::left_shin, shin), flat), "A riding shin pressed the snow");
    check(touches(on_deck(BodyPart::left_forearm, shin), flat) == 1,
          "A limb that reaches the snow left no imprint");
    // Kneeling: the knee beyond the board's edge presses, the shin over it does not.
    const BodyCapsule kneeling{{9.8f, -.1f, 10}, {10.35f, -.15f, 10}, .07f};
    const auto knee = body_imprints(on_deck(BodyPart::right_shin, kneeling), flat.grid, flat.cover);
    check(knee.all().size() == 1, "A knee in the snow left no imprint");
    check(knee.all()[0].to_a.x == 9.8f && std::abs(knee.all()[0].to_b.x - 10.15f) < 1e-4f,
          "The shin over the deck pressed the snow");

    // A hand dropping into the snow at 3 m/s.
    const BodyCapsule above{{12, top - .09f, 12}, {12.2f, top - .09f, 12}, .05f};
    const BodyCapsule down{{12, top - .06f, 12}, {12.2f, top - .02f, 12}, .05f};
    const auto landing = body_imprints(body_with(BodyPart::left_forearm, above, down), flat.grid, flat.cover);
    check(landing.all().size() == 1, "A falling hand left no imprint");
    const auto& hand = landing.all()[0];
    check(std::abs(hand.depth - .03f) < 1e-5f && hand.impact > 2.9f && std::abs(hand.velocity.y - 5.f) < 2.1f,
          "Wrong depth or impact of a falling hand");
    check(hand.to_a.y == top && hand.to_b.y == top && hand.from_a.y == top && hand.up == glm::vec3(0, -1, 0),
          "Imprint left the snow surface");
    check(hand.to_b.x == 12.2f && hand.to_a.x > 12.0f && hand.to_a.x < 12.11f, "Wrong stretch below the surface");
    check(std::abs(hand.half_width - std::sqrt(.05f * .05f - .02f * .02f)) < 1e-4f, "Wrong contact width");
    // Already touching: no second impact. After a cut: nothing sweeps in.
    check(body_imprints(body_with(BodyPart::left_forearm, down, down), flat.grid, flat.cover).all()[0].impact == 0,
          "Resting contact repeated its impact");
    const auto cut = body_imprints(body_with(BodyPart::left_forearm, above, down, false), flat.grid, flat.cover);
    check(cut.all()[0].impact == 0 && cut.all()[0].from_a == cut.all()[0].to_a &&
          cut.all()[0].velocity == glm::vec3(0), "A cut still swept the body");

    Flat rock;
    rock.cover.softness.fill(0.f);
    check(!touches(body_with(BodyPart::head, down, down), rock), "Bare rock took an imprint");
    const BodyCapsule high{{10, -1.4f, 10}, {10, -1.6f, 10}, .12f};
    check(!touches(body_with(BodyPart::head, high, high), flat), "A clear head left an imprint");
}

// A rider lying flat in the snow: every part presses.
void lying() {
    const Flat flat;
    RiderBodyTick body;
    body.continuous = true;
    for (unsigned i = 0; i < body_parts; ++i) {
        const float x = 20.f + float(i);
        body.now[i] = body.before[i] = {{x, top, 20}, {x, top, 20.3f}, .08f};
    }
    const auto imprints = body_imprints(body, flat.grid, flat.cover);
    check(imprints.all().size() == body_parts, "A lying body left a part out of the snow");
    for (const auto& imprint : imprints.all())
        check(std::abs(imprint.depth - .08f) < 1e-5f && std::abs(imprint.half_width - .08f) < 1e-5f &&
              std::abs(imprint.to_b.z - imprint.to_a.z - .3f) < 1e-5f, "A lying part pressed only partly");
}

// A respawn, a hidden rider or a teleport sweeps nothing from the old place.
void respawn() {
    const Flat flat;
    const auto pose = [](float x) {
        BodyPose result;
        result.capsules[unsigned(BodyPart::torso)] = {{x, -.1f, 10}, {x, -.1f, 10.4f}, .15f};
        return result;
    };
    const auto pressed = [&](const std::optional<RiderBodyTick>& body) {
        return body_imprints(*body, flat.grid, flat.cover).all()[0];
    };
    BodySweep sweep;
    check(!sweep.next(pose(10))->continuous, "The first tick swept from nowhere");
    check(sweep.next(pose(10.2f))->continuous, "A moving rider lost the sweep");
    check(!sweep.next(std::nullopt), "A hidden rider kept a body");
    const auto back = sweep.next(pose(10.3f));
    check(!back->continuous && pressed(back).from_a == pressed(back).to_a && pressed(back).impact == 0,
          "A respawn swept the body from before");
    const auto far = sweep.next(pose(40));
    check(!far->continuous && pressed(far).from_a.x == 40 && pressed(far).velocity == glm::vec3(0),
          "A teleport dragged the body across the snow");
}

constexpr std::string_view akiko = "data/characters/akiko/plrcnf.txt";

glm::vec2 board(const Installation& game, const PoseSampler& rig) {
    return rig.board_half_extent(game, {game, "data/boards/board_1/boardcnf.txt"});
}

float to_axis(glm::vec3 p, const BodyCapsule& c) {
    const auto axis = c.to - c.from;
    const float squared = glm::dot(axis, axis);
    const float t = squared > 0 ? std::clamp(glm::dot(p - c.from, axis) / squared, 0.f, 1.f) : 0.f;
    return glm::distance(p, c.from + axis * t);
}

// The capsules of a riding pose lie on the joints the game itself places.
void known_pose(const Installation& game) {
    PoseSampler rig(game, akiko, ReplayAnimation{});
    ReplayAnimation riding{};
    rig.set_live_pose(riding);
    const auto capsules = rig.body_capsules(glm::mat4(1));
    struct Joint { const char* point; BodyPart part; float within; };
    for (const auto& [name, part, within] : {Joint{"point_head", BodyPart::head, .15f},
             Joint{"point_lknee", BodyPart::left_shin, .1f}, Joint{"point_rknee", BodyPart::right_shin, .1f},
             Joint{"point_lfoot", BodyPart::left_shin, .15f}, Joint{"point_rfoot", BodyPart::right_shin, .15f},
             Joint{"point_lhand", BodyPart::left_forearm, .1f}, Joint{"point_rhand", BodyPart::right_forearm, .1f}}) {
        const std::array index{rig.info_point(name)};
        std::array<glm::vec3, 1> point;
        rig.info_points(index, point, riding);
        const float distance = to_axis(point[0], capsules[unsigned(part)]);
        check(distance < within, std::string(name) + " is " + std::to_string(distance) + " m off its capsule");
    }
}

// Riding upright with the deck on flat snow: the board carries the rider and
// nothing of the body touches.
void upright(const Installation& game) {
    const Flat flat;
    for (const auto id : playable_riders) {
        PoseSampler rig(game, "data/characters/" + std::string(id) + "/plrcnf.txt", ReplayAnimation{});
        const auto half = board(game, rig);
        // canting_down0 is the upright stance, .5 its flat board. Its ends and
        // the low stance (canting_down1) are carves where a knee does reach
        // the snow.
        for (const float phase : {.4f, .5f, .6f}) {
            ReplayAnimation frame{};
            frame.pose.first.first = {0, phase};
            rig.set_live_pose(frame);
            glm::mat4 placement(1);
            placement[3] = {32, -rig.composed_deck()[3].y, 32, 1};
            const auto pose = pose_body(rig, placement, half, flat.grid, true);
            const RiderBodyTick body{pose.capsules, pose.capsules, true, pose.deck};
            for (const auto& imprint : body_imprints(body, flat.grid, flat.cover).all())
                check(false, std::string(id) + " riding upright pressed the snow with part " +
                                 std::to_string(unsigned(imprint.part)));
        }
    }
}

bool same(const RiderBodyTick& a, const RiderBodyTick& b) {
    for (unsigned i = 0; i < body_parts; ++i)
        if (a.now[i].from != b.now[i].from || a.now[i].to != b.now[i].to || a.before[i].from != b.before[i].from)
            return false;
    return a.continuous == b.continuous && a.deck.center == b.deck.center;
}

// A recorded fall: a seek straight to a tick poses the same bodies as playing
// up to it with other samples drawn in between, and the tumble is in the snow.
void recorded_fall(const Installation& game) {
    std::vector<ReplayAnimation> animations;
    const auto path = read_replay_motion(game.require("data/levels/village/tracks/easy/replays/replay_3.dat"),
                                         true, &animations);
    const auto grid = read_terrain(game, "data/levels/village/tracks/easy/resource_config.txt");
    SnowCover cover;
    cover.softness.fill(1.f);
    PoseSampler seeking(game, akiko, animations), playing(game, akiko, animations);
    const auto half = board(game, seeking);
    RecordedBody sought(seeking, path, true, grid, half), played(playing, path, true, grid, half);
    constexpr std::size_t fall = 7969, up = 8308;
    unsigned pressed_ticks = 0;
    for (std::size_t tick = 0; tick <= up; ++tick) {
        const auto body = played.tick(tick);
        if (tick % 97 == 0) playing.sample_replay(replay_pair(path.points.size(), double(tick * 7 % up)), {});
        if (tick < fall) continue;
        for (const auto& imprint : body_imprints(body, grid, cover).all())
            if (imprint.part == BodyPart::torso || imprint.part == BodyPart::head) {
                ++pressed_ticks;
                break;
            }
    }
    check(same(sought.tick(up), played.tick(up)), "A seek posed another body than continuous play");
    for (const std::size_t tick : {std::size_t(0), fall, fall + 150, up})
        check(same(sought.tick(tick), played.tick(tick)), "A seek posed another body than continuous play");
    check(pressed_ticks > 100, "A recorded tumble barely touched the snow: " + std::to_string(pressed_ticks));
}

struct Distances {
    std::vector<float> all;
    float outside = 0, inside = 0, boot = 0;
    float quantile(float q) {
        const auto at = all.begin() + std::ptrdiff_t(q * float(all.size() - 1));
        std::ranges::nth_element(all, at);
        return *at;
    }
};

// Distance of every skin vertex to the surface of the capsules' union, in the
// drawn rider's local metres. Boots hang past the ankle ends by design.
void measure(const RiderPose& pose, const BodyCapsules& capsules, Distances& result) {
    const auto axes = glm::mat3(skeleton_to_recording(pose.flip_z));
    for (const auto& position : pose.positions) {
        const auto p = axes * glm::vec3(position);
        float best = 1e9f;
        bool boot = false;
        for (unsigned i = 0; i < body_parts; ++i) {
            const auto& c = capsules[i];
            const auto axis = c.to - c.from;
            const float t = std::clamp(glm::dot(p - c.from, axis) / glm::dot(axis, axis), 0.f, 1.f);
            const float signed_distance = glm::distance(p, c.from + axis * t) - c.radius;
            if (signed_distance >= best) continue;
            best = signed_distance;
            boot = t == 1.f && (i == unsigned(BodyPart::left_shin) || i == unsigned(BodyPart::right_shin));
        }
        if (boot) {
            result.boot = std::max(result.boot, best);
            continue;
        }
        result.all.push_back(std::abs(best));
        result.outside = std::max(result.outside, best);
        result.inside = std::max(result.inside, -best);
    }
}

// Slots of replay_animation.cpp's handle table.
struct PoseClass {
    const char* name;
    std::vector<unsigned> clips;
};
const std::vector<PoseClass>& pose_classes() {
    static const std::vector<PoseClass> classes{
        {"riding", {0, 1, 2, 3}},
        {"crouching", {4, 5, 11, 12, 13}},
        {"grabbing", {28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43}},
        {"falling", {17, 18, 19, 20, 21, 22, 23, 24, 25, 26}},
    };
    return classes;
}

void fit(const Installation& game) {
    std::vector<std::string> riders;
    for (const auto id : playable_riders) riders.emplace_back(id);
    for (unsigned i = 1; i <= 30; ++i) riders.push_back("bulk_" + std::to_string(i));
    riders.emplace_back("guide");
    std::printf("%-10s %-10s %7s %7s %7s %7s %7s\n", "rider", "pose", "median", "p95", "outside", "inside", "boot");
    std::map<std::string, Distances> totals;
    for (const auto& id : riders) {
        PoseSampler rig(game, "data/characters/" + id + "/plrcnf.txt", ReplayAnimation{});
        for (const auto& [name, clips] : pose_classes()) {
            Distances distances;
            for (const auto clip : clips)
                for (const float phase : {0.f, .37f, .63f, 1.f}) {
                    ReplayAnimation frame{};
                    frame.pose.first.first = {clip, phase};
                    rig.set_live_pose(frame);
                    const auto capsules = rig.body_capsules(glm::mat4(1));
                    for (const auto& capsule : capsules)
                        check(capsule.radius > .02f && capsule.radius < .25f &&
                              glm::distance(capsule.from, capsule.to) < 1.f, id + ": implausible capsule");
                    measure(rig.live_pose(0), capsules, distances);
                }
            const float median = distances.quantile(.5f), p95 = distances.quantile(.95f);
            if (id == "Akiko" || id == "Keith")
                std::printf("%-10s %-10s %7.3f %7.3f %7.3f %7.3f %7.3f\n", id.c_str(), name, median, p95,
                            distances.outside, distances.inside, distances.boot);
            auto& total = totals[name];
            total.all.insert(total.all.end(), distances.all.begin(), distances.all.end());
            total.outside = std::max(total.outside, distances.outside);
            total.inside = std::max(total.inside, distances.inside);
            total.boot = std::max(total.boot, distances.boot);
            check(median < .045f && p95 < .14f, id + " " + name + ": capsules do not fit the skin");
        }
        if (id == "Akiko" || id == "Keith") {
            const auto capsules = rig.body_capsules(glm::mat4(1));
            std::printf("%s radii:", id.c_str());
            for (const auto& capsule : capsules) std::printf(" %.3f", capsule.radius);
            std::printf("\n");
        }
    }
    for (auto& [name, total] : totals)
        std::printf("%-10s %-10s %7.3f %7.3f %7.3f %7.3f %7.3f  (%zu riders)\n", "all", name.c_str(),
                    total.quantile(.5f), total.quantile(.95f), total.outside, total.inside, total.boot,
                    riders.size());
}
} // namespace

int main(int argc, char** argv) try {
    imprints();
    lying();
    respawn();
    if (argc > 1) {
        const Installation game(argv[1]);
        known_pose(game);
        upright(game);
        recorded_fall(game);
        fit(game);
    }
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
