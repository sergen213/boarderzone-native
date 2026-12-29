#include "rival_pilot.hpp"
#include "ride_surface.hpp"
#include "start_body.hpp"

#include <array>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;
constexpr auto course = "Data/Levels/Village/Tracks/Easy/Resource_Config.txt";
void check(bool ok, const char* reason) {
    if (!ok) throw std::logic_error(reason);
}
bool near(float a, float b) { return std::abs(a - b) < .0001f; }

using Path = std::array<AiRoutePoint, 32>;
struct Fixture {
    fs::path root;
    Fixture() {
        auto pattern = (fs::temp_directory_path() / "boarder-pilot-XXXXXX").string();
        if (!mkdtemp(pattern.data())) throw std::runtime_error("Cannot create pilot fixture");
        root = pattern;
    }
    ~Fixture() { std::error_code ec; fs::remove_all(root, ec); }
    void populate() const {
        fs::create_directories(root / "Data/Characters");
        std::ofstream(root / "Data/Characters/plrgencnf.txt") << "jump_init_magnitude_factor=0.4;";
        std::ofstream(root / "Data/Characters/AI_Steering_Tweak_Config.txt") << R"(
            ai_evasion_range_sq=25; ai_evasion_short_sq=1; ai_evasion_too_short_sq=0.0125;
            ai_evasion_curve_modifier=0.5; ai_evasion_factor=0.015;
            ai_speed_fudge_factor=0.3; ai_squat_max_path_bend=0.09;
            small_deviation_compensation=0.1; large_deviation_compensation=0.25;
            surface_slant_compensation=0.2;
        )";
        const auto dir = root / "Data/Levels/Village/Tracks/Easy/AI_PATHS";
        fs::create_directories(dir);
        auto save = [&](unsigned index, const Path& path) {
            std::ofstream out(dir / ("AI_Path_" + std::to_string(index) + ".dat"), std::ios::binary);
            out.exceptions(std::ios::failbit | std::ios::badbit);
            const auto bytes = encode_ai_route(path);
            out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        };
        Path straight;
        for (std::size_t i = 0; i < straight.size(); ++i) straight[i] = {1, 10, 4 * float(i) - 8, 0};
        save(0, straight);
        auto jump = straight;
        jump[1] = {2, 10, -4, 1};
        save(1, jump);
        auto blocked = straight;
        blocked[18].tag = blocked[19].tag = 3;
        save(2, blocked);
        auto duplicate = straight;
        duplicate[2].x = duplicate[3].x = duplicate[4].x = 12;
        duplicate[0] = duplicate[1] = duplicate[2];
        duplicate[6] = duplicate[7];
        save(3, duplicate);
        auto close = straight;
        close[18] = close[19] = close[17];
        close[19].x += 1.f / 2048;
        save(4, close);
        auto short_span = straight;
        short_span[0] = {1, 0, 0, 0};
        short_span[1] = {1, .00028f, .00096f, 0};
        short_span[2] = {1, 0, 4, 0};
        save(5, short_span);
        auto bend = straight;
        bend[0] = {1, 0, -8, 0};
        bend[1] = {1, 0, -4, 10};
        bend[2] = {1, 1.8218483f, 0, 0};
        save(6, bend);
        auto learned_jump = straight;
        learned_jump[2] = {2, 10, 0, .4f};
        save(7, learned_jump);
        auto opening = straight;
        opening[0] = {2, 10, -8, 1};
        opening[2] = {2, 10, 0, 1};
        save(8, opening);
        opening[0].tag = 3;
        save(9, opening);
        auto late_markers = straight;
        // Keep the approach from learning at the advanced cursor and
        // overwriting the first jump's parameter before it is selected.
        for (auto& point : late_markers) point.parameter = 25;
        late_markers[24] = {2, 10, 88, 1};
        late_markers[25].tag = 3;
        late_markers[26] = {2, 10, 96, 1};
        save(10, late_markers);
    }
};

const HeightField flat{8, 8, 1, std::vector<float>(64)};
struct Run {
    RivalPath path;
    RivalPilot pilot;
    RivalFrame frame{{10, 0, -8}, {}, {1, 0, 0}, 0, 1, false, false, {0, 0, 1}};
    std::uint32_t seed = 4;
    explicit Run(const Installation& game, unsigned route = 0, PathStatistics initial = {})
        : path(game, course, route, initial), pilot(game, path) {}
    void restart() { path.restart(); pilot.restart(path); }
    RivalCommand tick(RecoveryView view = {}, float elapsed = 0) { return pilot.drive(flat, frame, {}, view, seed, elapsed); }
};

void optional_tuning() {
    const Fixture fixture;
    fixture.populate();
    const auto file = fixture.root / "Data/Characters/AI_Steering_Tweak_Config.txt";
    fs::remove(file);
    Run untuned{Installation(fixture.root)};
    untuned.frame.position.x = 9;
    check(near(untuned.tick().keys.steering, std::atan(.25f)),
          "Missing steering file should leave small deviations uncompensated");

    std::ofstream(file) << "small_deviation_compensation=0.125;";
    Run tuned{Installation(fixture.root)};
    tuned.frame.position.x = 9;
    tuned.frame.speed = 8;
    auto other = tuned.frame;
    other.position.z += 6;
    const auto turn = tuned.pilot.drive(flat, tuned.frame, {&other, 1}, {}, tuned.seed, 0);
    check(near(turn.keys.steering, std::atan(.25f) + .125f - .16f * std::exp(-3.6f)),
          "Sparse steering file lost either the override or the default six-meter passing response");
    tuned.frame.speed = 20;
    check(near(tuned.tick().brake, 4.8f), "Sparse steering file changed learned speed compensation");

    std::ofstream(file) << R"(
        ai_squat_max_path_bend=0.005; ai_squat_max_path_bend=0.09;
        AI_SQUAT_MAX_PATH_BEND=0;
        ai_speed_fudge_factor=0; ai_speed_fudge_factor=0.5;
        small_deviation_compensation=0.25; small_deviation_compensation=0.0025;
        SMALL_DEVIATION_COMPENSATION=0.5;
    )";
    const Installation game(fixture.root);
    Run bend(game, 6);
    bend.frame.position.x = 0;
    bend.frame.speed = 8;
    check(bend.tick().keys.push, "Bend anticipation ignored the last exact squat threshold");

    Run straight(game);
    straight.frame.position.x = 9;
    straight.frame.speed = 8;
    straight.tick(); // Learn 12 at A and 16 at B.
    straight.frame.speed = 20;
    const auto braking = straight.tick();
    check(braking.brake == 4 && near(braking.keys.steering, std::atan(.25f) + .0025f),
          "Repeated tuning changed the learned limit or forced a turn below the brake override threshold");
}

void steering_and_speed(const Installation& game) {
    Run run(game);
    run.frame.position.x = 9.5f;
    run.frame.speed = 8;
    const auto start = run.tick();
    check(near(start.keys.steering, std::atan(.125f) + .01f) && start.keys.push && start.keys.crouch,
          "Half-meter correction, direct axis or start push differs");
    run.frame.reversed = true;
    run.frame.state = 2;
    // The opening span is behind the default observer. The previous
    // state-1 request still applies until the next input dispatch.
    const auto reversed = run.tick();
    check(near(reversed.keys.steering, -start.keys.steering) && reversed.simplify && !run.tick().simplify,
          "Reversed stance or delayed state-2 collision flag differs");
    run.frame.position.x = 8;
    run.frame.speed = 20;
    const auto braking = run.tick();
    check(near(braking.brake, 4.8f) && braking.keys.steering == -.99f && !braking.keys.push && !braking.keys.crouch,
          "Learned limit failed to brake or saturate the axis");
    run.restart();
    const auto fresh = run.tick();
    check(fresh.brake == 0 && near(fresh.keys.steering, -std::atan(.5f) - .1f),
          "Restart retained learned limits or applied large correction before point 11");

    Run duplicate(game, 3);
    duplicate.frame.position.z = 0;
    check(duplicate.tick().keys.steering == 0 && duplicate.tick().keys.steering == 0 &&
          near(duplicate.tick().keys.steering, std::atan(.5f) + .1f),
          "Provisional cursor survived placement or skipped both duplicate spans in one tick");
    duplicate.frame.position.z = 25;
    for (int i = 0; i < 4; ++i) duplicate.tick();
    duplicate.frame.position.x = 9;
    check(duplicate.tick().keys.steering == 0 && duplicate.tick().keys.steering > .3f,
          "Duplicate segment did not skip exactly one input tick");
}

void unordered_turns(const Installation& game) {
    Run run(game);
    run.frame.speed = 8;
    // At t == 1 the duplicate outgoing point puts the target on the rider.
    // An accepted pass to the left must not pull the turn off the low stop.
    run.path.track.points[2] = run.path.track.points[1];
    run.frame.position.z = -4;
    auto other = run.frame;
    other.position += glm::vec3(-1, 0, 2);
    const auto passing = run.pilot.drive(flat, run.frame, {&other, 1}, {}, run.seed, 0);
    check(passing.keys.steering == -1 && !passing.keys.crouch && !run.tick().simplify,
          "Coincident sight target lost the passing clamp or skipped contact restoration");

    // The stored right axis dotted with (3,0,4) times Inv_Sqrt(25)
    // gives 1.0000000233. Clipping before asin would turn right instead.
    Run rounded(game);
    rounded.frame.position.x = 7;
    rounded.frame.right = {.6f, 0, .8f};
    rounded.frame.speed = 8;
    rounded.path.parameters[1] = 10;
    const auto braking = rounded.tick();
    check(braking.brake == 4 && braking.keys.steering == -.99f && !braking.keys.crouch,
          "Out-of-domain sight angle did not reach the lower stop before braking");
    std::array<RivalFrame, 15> crowd{};
    const auto crowded = rounded.pilot.drive(flat, rounded.frame, crowd, {}, rounded.seed, 0);
    check(crowded.brake == 4 && crowded.keys.steering == -1 && crowded.keys.crouch && crowded.keys.push,
          "Crowded pilot clamped an unordered turn before the push, squat and brake gates");
}

void shared_limits(const Installation& game) {
    Run leader(game);
    RivalPilot follower(game, leader.path);
    leader.frame.speed = 8;
    leader.tick(); // points 0 and 1 receive 10.4 and 16
    auto behind = leader.frame;
    behind.speed = 20;
    const auto follow = [&] { return follower.drive(flat, behind, {}, {}, leader.seed, 0); };
    check(near(follow().brake, 4.8f), "Second pilot missed the leader's same-tick speed limit");

    leader.frame.position.z = -3;
    leader.tick();
    leader.frame.position.z = 1;
    leader.tick(); // learn at points 2 and 3, not over the first pair
    check(near(follow().brake, 4.8f), "Later learning erased a limit still ahead of another pilot");
    Run separate(game);
    separate.frame = behind;
    check(!separate.tick().brake, "Learned speeds leaked into another grid");
    leader.restart();
    follower.restart(leader.path);
    check(!follow().brake, "Restart did not restore the original route parameters");
}

void rebind_path(const Installation& game) {
    Run run(game);
    RivalPath jump_path(game, course, 1);
    run.frame.position.z = -3;
    run.frame.speed = 8;
    run.tick({}, 3.5f); // Advance the old cursor to 1 on a route without jumps.

    run.pilot.restart(jump_path);
    run.frame.position.z = -8;
    run.frame.speed = 5;
    check(run.tick({}, 1.25f).keys.jump && jump_path.statistics.seconds == 1.25f &&
          run.path.statistics.seconds == 3.5f,
          "Rebound pilot missed the new path's opening jump or still updated the old path");
}

void shared_statistics(const Installation& game) {
    Run first(game, 0, {40, 7});
    RivalPilot second(game, first.path);
    auto other = first.frame;
    auto& path = first.path;
    const auto& posted = path.published;
    first.frame.terminal = true;
    first.tick({}, 45.125f);
    check(posted && posted->seconds == 45.125f && posted->teleports == 7,
          "Slower finish did not publish the raw timer and imported warp count");

    other.position.z = 120;
    for (int i = 0; i < 16; ++i) second.drive(flat, other, {}, {}, first.seed, 46);
    other.position.z = 56;
    for (int i = 0; i < 201; ++i) second.drive(flat, other, {}, {}, first.seed, 48);
    check(path.statistics.seconds == 48 && path.statistics.teleports == 8 &&
          posted && posted->seconds == 45.125f && posted->teleports == 7,
          "An unfinished pilot missed its warp or overwrote the reported finish");
    first.tick({}, 45.125f);
    check(posted && posted->seconds == 45.125f && posted->teleports == 8,
          "A latched finish did not republish the other pilot's warp");
    other.terminal = true;
    second.drive(flat, other, {}, {}, first.seed, 52.875f);
    check(posted && posted->seconds == 52.875f && posted->teleports == 8,
          "Shared route kept the fastest time instead of the last finished pilot");
    first.restart();
    check(!posted && path.statistics.seconds == 40 && path.statistics.teleports == 7,
          "Grid restart did not restore the original summary row");
}

void projection_and_limits(const Installation& game) {
    // The squared length lies below 1e-6f, but rounds up to it.
    Run tiny(game, 5);
    tiny.frame.position = {};
    const auto skipped = tiny.tick();
    check(skipped.keys.steering == 0 && !skipped.keys.crouch && tiny.tick().keys.crouch,
          "Near-duplicate span was projected instead of skipping one tick");

    // The bend is just under .09f; rounding the outgoing Z raises it above.
    Run bend(game, 6);
    bend.frame.position.x = 0;
    bend.frame.speed = 5;
    const auto slow = bend.tick();
    check(slow.keys.push && slow.keys.crouch && slow.brake == 0, "Lost squat at a shallow bend or braked at 5");
    bend.frame.speed = 10;
    const auto limit = bend.tick();
    check(limit.keys.push && !limit.keys.crouch && limit.brake == 5,
          "Squat must include the next limit while braking uses the current point");
    bend.frame.speed = 11;
    check(!bend.tick().keys.push, "Squatted above the next speed limit");
    bend.frame.speed = 0;
    bend.frame.position.x = -10;
    check(bend.tick().keys.steering == 1, "Solo steering exceeded the raw axis range");
}

void jump_and_trick(const Installation& game) {
    Run opening(game, 8);
    opening.frame.speed = 8;
    check(!opening.tick().keys.jump, "Charged a jump already at the starting cursor");
    opening.frame.position.z = -3;
    check(!opening.tick().keys.jump && opening.tick().keys.jump,
          "Passing a first-sample jump lost the next marker or charged it too early");
    Run obstacle(game, 9);
    obstacle.frame.speed = 8;
    const RecoveryView distant{{10, 0, -100}};
    obstacle.tick(distant);
    check(!obstacle.tick(distant).simplify && obstacle.path.parameters[0] == 1,
          "First-sample obstacle allowed simplified collisions or speed learning");

    // Crossing 0 -> 1 learns at 1 and 2. Point 2 is a jump whose
    // original parameter gives zero charge range, not the new 2 * speed.
    Run crossing(game, 7);
    crossing.frame.position.z = -3;
    crossing.frame.speed = 8;
    check(crossing.tick().keys.jump, "Jump did not use the speed learned on the crossing tick");
    crossing.frame.speed = 20;
    const auto charging = crossing.tick();
    check(charging.keys.jump && charging.brake == 0, "Braked against a learned limit while charging");

    Run run(game, 1);
    run.frame.speed = 4;
    check(!run.tick().keys.jump, "Jump threshold incorrectly included equality");
    run.frame.speed = 5;
    check(run.tick().keys.jump, "Jump marker did not charge");
    run.frame.position.x = 9;
    const auto held = run.tick();
    check(held.keys.jump && near(held.keys.steering, .1f), "Charging did not sight parallel to the path");
    run.frame.position.z = -4;
    check(run.tick().keys.jump, "Advanced the cursor at t == 1");
    run.frame.position.z = -3;
    check(!run.tick().keys.jump, "Did not release after crossing the jump marker");

    // Cold US Village Easy trace, race seed F9FD817A. Supply the state at
    // each selector entry, not the race's intervening RNG schedule.
    constexpr struct GrabChoice {
        std::uint32_t before, after;
        bool modifier;
    } choices[]{
        {0x0efc6350u, 0xc5e9a1e5u, true},  // Lane 1, step 1248: 0782, 401F, 45E9
        {0xadfffcd0u, 0x0aea7165u, false}, // Lane 5, step 1752: 6BBD, 679B, 0AEA
    };
    for (const auto& choice : choices) {
        const auto matches = [&choice](const RideInputState& keys) {
            return keys.horizontal == 1 && keys.longitudinal == 1 && keys.trick == choice.modifier;
        };
        run.seed = choice.before;
        run.frame.state = 6;
        check(matches(run.tick().keys) && run.seed == choice.after,
              "Airborne input must use the third word for the grab modifier and keep both axes at +1");
        run.frame.state = 7;
        check(matches(run.tick().keys) && run.seed == choice.after,
              "Airborne input must retain the chosen axes and modifier without another draw");

        run.frame.state = 8;
        const auto landing = run.tick();
        check(!landing.keys.trick && !landing.keys.horizontal && !landing.keys.longitudinal,
              "Landing steering must clear the trick button and both trick axes");
    }
    run.restart();
    run.frame.state = 1;
    run.frame.position = {10, 0, -8};
    const auto restarted = run.tick();
    check(restarted.keys.jump && !restarted.keys.horizontal && !restarted.keys.longitudinal && !restarted.keys.trick,
          "Restart must restore the opening jump and reset both raw axes");
}

void late_route_markers(const Installation& game) {
    Run run(game, 10);
    const RecoveryView distant{{10, 0, -100}};
    const auto drive_at = [&](float z, float time = 0) {
        run.frame.position.z = z;
        return run.tick(distant, time);
    };
    for (std::size_t i = 1; i <= 23; ++i)
        drive_at(run.path.track.points[i].z + .5f);

    run.frame.speed = 20;
    check(drive_at(84.5f).keys.jump, "Missed the first late jump");
    const auto release = drive_at(88.5f);
    check(!release.keys.jump && !release.simplify, "Reaching the marker must release the jump in the obstacle window");
    check(!drive_at(92).keys.jump, "Selected the next jump before passing the old marker");
    check(!drive_at(92.5f).keys.jump, "Charged the next jump on the marker-scan tick");
    const auto charge = drive_at(92.5f);
    check(charge.keys.jump && !charge.simplify, "The intervening obstacle hid the next jump or allowed simplified collisions");
    check(!drive_at(96.5f).keys.jump, "Did not release the last jump on reaching its marker");
    check(!drive_at(100.5f).simplify, "Crossing the jump discarded the obstacle from the old steering span");
    const auto past_markers = drive_at(100.5f);
    check(past_markers.simplify && !past_markers.keys.jump,
          "Passing the last marker must restore simplified collisions without selecting a new jump");

    run.frame.speed = 8;
    run.frame.position.x = 9.5f;
    drive_at(104.5f);
    check(drive_at(108).keys.steering > 0, "Stopped steering at the last active span's exact endpoint");
    const auto crossing = drive_at(108.5f);
    check(crossing.keys.steering > 0 && crossing.keys.crouch && crossing.keys.push,
          "Skipped the last steering update when crossing into the coasting span");
    const auto coasting = drive_at(108.5f, 30);
    check(coasting.keys.steering == 0 && coasting.keys.crouch && coasting.keys.push &&
          run.path.statistics.seconds == 30 && !run.path.published,
          "Coasting must clear only steering, update the clock and not post a finish");
    run.frame.terminal = true;
    const auto finished = drive_at(109, 31);
    check(finished.keys.steering == -1 && !finished.keys.crouch && !finished.keys.push &&
          run.path.published && run.path.published->seconds == 31,
          "The finish latch must still take effect when the pilot is already coasting");
}

void finished_opponent(const Installation& game) {
    Run finished(game);
    finished.frame.position = {9, 0, -6};
    finished.frame.state = 6;
    finished.frame.reversed = true;
    finished.seed = 0x0efc6350u;
    check(finished.tick().keys.trick, "Airborne setup did not select the alternate grab");

    const auto seed = finished.seed;
    finished.frame.terminal = true;
    const auto runout = finished.tick({}, 31);
    check(runout.keys.steering == -1 && runout.keys.horizontal == 1 && runout.keys.longitudinal == 1 &&
          !runout.keys.trick && finished.seed == seed && finished.pilot.can_collide(),
          "Finishing in switch stance lost the held gesture, redrew it or disabled rider contact");

    Run following(game);
    following.frame.speed = 8;
    following.frame.velocity = {0, 0, 8};
    const RecoveryView distant{{10, 0, -100}};
    check(following.tick(distant).keys.steering == 0, "The unobstructed line must stay straight");
    // A slower rider two metres ahead and one metre left still affects the
    // passing turn after finishing (US 1012c014, EU 1012bf74).
    const auto passing = following.pilot.drive(flat, following.frame, {&finished.frame, 1}, distant, following.seed, 31);
    check(near(passing.keys.steering, .12f * std::exp(-2.5f)) && passing.simplify &&
          !following.tick(distant).simplify,
          "A finished rival no longer steered the unfinished rider or restored its scenery contacts");
}

void collision_range(const Installation& game) {
    Run run(game);
    run.frame.position.z = 16;
    const RecoveryView distant{{10, 0, -64}};
    check(!run.tick(distant).simplify, "Steering modified contacts in the same tick");
    run.frame.state = 2;
    const auto edge = run.tick(distant);
    check(edge.simplify && !edge.pose_hidden, "Contact range at 80 m changed the visible pose cadence");

    // Z² + Y² rounds up before adding X², putting the stored norm exactly
    // at 6400. Adding X² and Y² first would put it one float below.
    Run rounded(game);
    const RecoveryView offset{{17 * 0x1p-35f, 0, 0x1p-19f}};
    rounded.frame.position = {0x1p-7f, 31 * 0x1p-24f, 80};
    rounded.tick(offset);
    check(rounded.tick(offset).simplify, "Observer range lost the Z-first squared-distance sum");
    rounded.frame.position.y = 29 * 0x1p-24f;
    check(!rounded.tick(offset).simplify, "Observer range rounded a nearby rider out to 80 m");

    run.frame.state = 1;
    check(!run.tick(distant).simplify, "State 2 did not restore contacts on the next tick");
    check(!run.tick({{10, 0, -63.9f}}).simplify, "Nearby visible rider passed through scenery");
    check(run.tick({{10, 0, 21}}).simplify, "Off-camera threshold must be strict at 5 m");
    const auto behind = run.tick({{10, 0, 20.9f}});
    check(!behind.simplify && behind.pose_hidden, "Hidden rider within five metres lost full scenery contacts");
    check(!run.tick({{10, 0, -104}}).pose_hidden && run.tick({{10, 0, -104.01f}}).pose_hidden,
          "Pre-move pose visibility must include exactly 120 metres");
    run.restart();
    check(!run.tick(distant).simplify, "Restart retained the previous steering request");
    run.frame.terminal = true;
    run.frame.state = 6;
    const auto seed = run.seed;
    const auto finished = run.tick(distant);
    check(finished.keys.steering == -1 && !finished.keys.push && !finished.keys.jump && run.seed == seed,
          "Finished rider did not coast under the finish latch");
}

void crowded_field(const Installation& game) {
    Run run(game);
    run.frame.speed = 8;
    std::array<RivalFrame, 15> others;
    others.fill(run.frame);
    for (auto& other : others) other.position.x += 20;
    others.front().position = {10, 0, -6};
    const RecoveryView watching{{10, 0, -10}};
    auto tick = [&](std::size_t count) {
        return run.pilot.drive(flat, run.frame, std::span(others).first(count), watching, run.seed, 0);
    };
    const auto ordinary = tick(14);
    check(!ordinary.pose_hidden && run.pilot.can_collide() && ordinary.keys.steering < 0,
          "Fourteen pilots lost visibility, contact or the passing correction");
    const auto crowded = tick(15);
    check(crowded.pose_hidden && !crowded.blink_hidden && !crowded.simplify &&
          !run.pilot.can_collide() && crowded.keys.steering == 0,
          "Fifteen-pilot gate confused hidden poses and rider contacts with scenery or recovery");
    run.restart();
    check(run.pilot.can_collide() && !tick(14).pose_hidden, "Crowded field leaked into the next grid");
}

void recovery(const Installation& game) {
    Run run(game, 2);
    run.frame.position.z = 100;
    for (int i = 0; i < 16; ++i) run.tick();
    run.frame.position.z = 60; // cursor 16, nearest point 17, next two are type 3
    for (int i = 0; i < 200; ++i) check(!run.tick().teleport, "Recovered before the stall threshold");
    const RecoveryView watching{{40, 0, 60}, {-1, 0, 0}};
    const auto nearby = run.tick(watching);
    check(!nearby.teleport && !nearby.simplify, "Recovered in view or simplified a type-3 span");
    const auto recovery = run.tick({watching.eye, {1, 0, 0}});
    check(recovery.teleport && recovery.teleport->position == glm::vec3(10, 2, 72) &&
          recovery.teleport->direction == glm::vec3(0, 0, -4), "Type-3 skip moved the recovery aim with the spawn");
    for (int tick = 1; tick <= 25; ++tick) {
        const auto next = run.tick();
        check(!next.teleport && next.blink_hidden == (tick < 13 || tick == 25),
              "Recovery repeated or did not blink on a 25-tick cycle");
    }
    check(!run.pilot.can_collide(), "Recovering pilot collided during the blink cycle");
    for (int tick = 26; tick <= 500; ++tick) {
        run.tick(watching);
        check(run.pilot.can_collide() == (tick == 500), "Collision cooldown did not expire on the last decrement");
    }
    check(!watching.protects({9.99f, 0, 60}), "Visible rider beyond 30 m prevented recovery");
    check(watching.shows_rival({-80, 0, 60}) && !watching.shows_rival({-80.01f, 0, 60}),
          "Rival visibility must include 120 m without using the shorter contact range");
    check(watching.shows_rival({44, 0, 60}) && !watching.shows_rival({44.01f, 0, 60}),
          "Rival visibility lost the radius allowance behind the camera");
    check(!RecoveryView{watching.eye, watching.forward, 10}.shows_rival({26, 0, 60}),
          "Rider beyond the camera cone emitted snow");
    check(watching.protects({40, 0, 65}) && !watching.protects({40, 0, 65.1f}),
          "Cone apex did not allow for rider radius");
    check(!RecoveryView{{40, 0, 60}, {-1, 0, 0}, 10}.protects({26, 0, 60}),
          "Short observer depth did not allow recovery");
    check(RecoveryView{{0, 100, 0}, {0, -.6f, .8f}}.protects({6.7494783f, 99, 1}),
          "Rounding the vertical apex exposed a rider just inside the cone");
    check(!RecoveryView{{}, {0, -.8f, .6f}}.protects({6.302518f, 0, 2}),
          "Rounding depth before projection hid a rider just outside the cone");

    Run grazing(game);
    grazing.frame.position.z = 120;
    for (int i = 0; i < 16; ++i) grazing.tick();
    // Both positions are within 30 m of the observer above the course.
    // At the first, cross-multiplication rounds to equality.
    const RecoveryView grazing_view{{0, -0x1.d97a0cp3f, 0}};
    grazing.frame.position = {0x1.3d5b74p1f, 0, 8};
    for (int i = 0; i < 200; ++i) grazing.tick(grazing_view);
    check(!grazing.tick(grazing_view).teleport, "Warped a stalled rival just inside the observer cone");
    grazing.frame.position.x = 0x1.3d5b76p1f;
    const auto exposed = grazing.tick(grazing_view);
    check(exposed.teleport && exposed.teleport->position == glm::vec3(10, 2, 60),
          "Did not warp immediately after the stalled rival left the observer cone");

    auto stall = [](Run& rival, int cursor, glm::vec3 position) {
        rival.frame.position.z = 120;
        for (int i = 0; i < cursor; ++i) rival.tick();
        rival.frame.position = position;
        for (int i = 0; i < 200; ++i) rival.tick();
        return rival.tick().teleport;
    };
    Run crossing(game);
    check(!stall(crossing, 15, {10, 0, 56}), "Stalled pilot recovered before point 16");
    crossing.frame.position.z = 57;
    crossing.tick();
    crossing.frame.position.z = 60;
    for (int i = 0; i < 200; ++i)
        check(!crossing.tick().teleport, "Crossing retained the previous span's stall count");
    crossing.frame.state = 6;
    const auto seed = crossing.seed;
    const auto rescued = crossing.tick();
    check(rescued.teleport && crossing.seed == seed && !rescued.keys.horizontal,
          "Stall at the exact endpoint chose an aerial trick instead of recovering");

    Run behind(game);
    const auto lagging = stall(behind, 16, {10, 0, 48});
    check(lagging && lagging->position.z == 60 && lagging->direction.z == -4,
          "Falling behind the cursor moved the spawn back or the aim forward");

    Run close(game, 4);
    const auto distinct = stall(close, 16, {10, 0, 56});
    check(distinct && distinct->direction == glm::vec3(1.f / 2048, 0, 0),
          "Recovery must skip exact duplicates but retain sub-millimeter headings");
    const auto rotation = start_rotation({0, 1, 0}, distinct->direction);
    check(near(rotation[2], 1) && near(rotation[8], 0), "Short warp heading lost its forward axis at launch");

    // No padding follows the last route record. Neither exhausted scan
    // may start the cooldown or pass a zero heading to the physics reset.
    Run blocked(game);
    auto& tags = blocked.path.track.tags;
    for (std::size_t i = 17; i < tags.size(); ++i) tags[i] = 3;
    check(!stall(blocked, 16, {10, 0, 56}) && blocked.pilot.can_collide(),
          "Recovered beyond a trailing run of blocked points");

    Run repeated(game);
    auto& points = repeated.path.track.points;
    for (std::size_t i = 17; i < points.size(); ++i) points[i] = {0, 0, 60};
    points.back().x = -0.f;
    check(!stall(repeated, 16, {10, 0, 56}) && repeated.pilot.can_collide(),
          "Duplicate route tail supplied a zero warp direction");
    repeated.restart();
    points.back().x = 1;
    const auto tail = stall(repeated, 16, {10, 0, 56});
    check(tail && tail->direction == glm::vec3(1, 0, 0) && !repeated.pilot.can_collide(),
          "Recovery ignored the only distinct heading at the end of the route");

    Run midpoint(game);
    // Points 16 and 17 are both 4 + 25/2^26 squared meters away. The
    // first distance rounds up on storage, so the second wins the comparison.
    const auto rounded = stall(midpoint, 16, {10 + 5.f / 8192, 0, 58});
    check(rounded && rounded->position.z == 64, "Recovery did not round the stored nearest distance");

    // Point zero is at (10, -8). One float step inward puts the squared
    // distance just below the limit, though it still rounds to 1e10f.
    Run inside(game);
    const auto allowed = stall(inside, 16, {60010.f - 1.f / 256, 0, -80008});
    check(allowed && allowed->position.z == 60 && allowed->direction.z == -60,
          "Rounded away the only AI recovery candidate within range");
    Run outside(game);
    bool rejected = false;
    try {
        stall(outside, 16, {60010, 0, -80008});
    } catch (const std::runtime_error&) {
        rejected = true;
    }
    check(rejected, "Recovered from a route exactly 100000 units away");

    Run boundary(game);
    const auto last = stall(boundary, 28, {10, 0, 104});
    check(last && last->position.z == 108, "Recovery rejected the last eligible nearest point");
    // The last legal warp puts the cursor in the coasting span. The
    // route-end return precedes the cooldown decrement in both originals.
    boundary.frame.position = last->position;
    boundary.frame.falling = true;
    boundary.frame.state = 7;
    const RecoveryView watching_tail{{10, 2, 100}};
    const auto tail_seed = boundary.seed;
    for (int tick = 1; tick <= 501; ++tick) {
        const auto coast = boundary.tick(watching_tail, tick * .01f);
        const bool hidden = tick % 25 < 13;
        check(coast.keys.steering == 0 && !coast.teleport && !boundary.pilot.can_collide(),
              "Coasting during a fall must not repeat recovery or enable rider contacts");
        check(coast.blink_hidden == hidden && coast.pose_hidden == hidden,
              "Coasting during a fall must keep blinking in view");
    }
    check(boundary.seed == tail_seed && boundary.path.statistics.seconds == 501 * .01f &&
          boundary.path.statistics.teleports == 1 && !boundary.path.published,
          "A fall in the coasting span must update the clock without choosing a trick or posting a finish");

    Run end(game);
    check(!stall(end, 28, {10, 0, 108}) && end.path.statistics.teleports == 0,
          "Performed or charged a warp with fewer than four points left");
    end.frame.position.x = 9;
    check(end.tick().keys.steering == 0, "Refused recovery did not advance into the coasting span");
}

void installed(const Installation& game) {
    const auto terrain = read_terrain(game, course);
    Run run(game);
    const auto spawn = read_solo_spawn(game, course);
    run.frame.position = spawn.position;
    const auto first = run.pilot.drive(terrain, run.frame, {}, {}, run.seed, 0);
    // Village Easy route zero begins with a duplicate. Points 1..3 then
    // project the target 1.66809 m left and 2.09119 m ahead of this start.
    check(first.keys.steering == 0 && !first.keys.crouch && !first.teleport && !first.brake,
          "Village Easy route zero missed its duplicate opening span");
    const auto second = run.pilot.drive(terrain, run.frame, {}, {}, run.seed, 0);
    const auto normal = ride_surface_normal(terrain, spawn.position.x, spawn.position.z);
    check(near(second.keys.steering, -.773323f - normal.x * .2f),
          "Village Easy route zero did not steer from the first distinct span");
}
} // namespace

int main(int argc, char** argv) {
    try {
        const Fixture fixture;
        fixture.populate();
        const Installation game(fixture.root);
        optional_tuning();
        steering_and_speed(game);
        unordered_turns(game);
        shared_limits(game);
        rebind_path(game);
        shared_statistics(game);
        projection_and_limits(game);
        jump_and_trick(game);
        late_route_markers(game);
        finished_opponent(game);
        collision_range(game);
        crowded_field(game);
        recovery(game);
        for (int i = 1; i < argc; ++i) installed(Installation(argv[i]));
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
