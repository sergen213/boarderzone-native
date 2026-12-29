#include "review_actor.hpp"
#include "replay_transform.hpp"
#include "rival_pilot.hpp"
#include <initializer_list>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

Trajectory track(std::initializer_list<float> heights) {
    Trajectory motion;
    for (const float z : heights) {
        motion.points.push_back({0, 0, z});
        motion.orientations.emplace_back(1.f);
        motion.cant_angles.push_back(z * .125f);
        motion.no_contact.push_back(0);
    }
    motion.no_contact.front() = 1;
    return motion;
}

const RecoveryView ahead{};
const RecoveryView behind{{0, 0, 0}, {0, 0, -1}, 200};

void actors_have_distinct_boundaries() {
    auto human_path = track({10, 12, 15, 20, 22, 24});
    human_path.orientations[1] = glm::mat3(glm::vec3(0, 0, -1), glm::vec3(0, 1, 0), glm::vec3(1, 0, 0));
    const auto ai_path = track({40, 45, 54});
    ReviewActor human(human_path), cpu(ai_path);
    require(human.step(.5f, ahead, false, true) == ReviewStep::advanced && human.frame().origin.z == 11 &&
            human.frame().velocity.z == 200 && human.frame().cant == 1.375f && human.frame().airborne,
            "Half speed changed the segment velocity or blended its contact byte");
    require(human.frame().basis[0].x > 0.f && human.frame().basis[0].z < 0.f,
            "Geometry used a recorded endpoint basis instead of correcting the blended basis");
    require(cpu.step(1.f, ahead, false, false) == ReviewStep::advanced && cpu.frame().origin.z == 45,
            "The shorter actor did not begin on its own motion path");
    require(cpu.step(1.f, ahead, false, false) == ReviewStep::advanced && cpu.frame().cursor == 1 &&
            cpu.frame().pair.current == 1 && cpu.frame().velocity.z == 900 && !cpu.frame().airborne,
            "An even secondary tail wrapped or failed to redirect its segment");
    require(human.step(4.5f, ahead, false, true) == ReviewStep::advanced && human.frame().origin.z == 24 &&
            human.frame().pair.current == 4 && human.frame().pair.fraction == 1,
            "The odd final target cursor skipped the last valid pair");
    require(human.step(.25f, ahead, false, true) == ReviewStep::rewind && cpu.frame().cursor == 1,
            "The target failed to request rewind at its own boundary or changed a sibling");
    require(cpu.step(-1.f, ahead, false, false) == ReviewStep::advanced && cpu.frame().origin.z == 40 &&
            cpu.frame().pair.current == 0 && cpu.frame().airborne,
            "Reverse did not reenter the shorter track at exact zero");
    require(cpu.step(-.5f, ahead, false, false) == ReviewStep::stop && cpu.frame().cursor == 0,
            "Negative overshoot did not stop rates at zero");

    ReviewActor even(ai_path);
    even.step(1.f, ahead, false, true);
    require(even.step(1.f, ahead, false, true) == ReviewStep::rewind,
            "The even target final cursor incorrectly became a new segment");
    const auto one = track({24});
    ReviewActor singleton(one);
    require(singleton.step(1.f, ahead, false, true) == ReviewStep::advanced && singleton.frame().origin.z == 24 &&
            singleton.frame().pair.current == singleton.frame().pair.next && singleton.frame().velocity == glm::vec3(0),
            "A one-record target did not hold its only pose safely");
}

void samples_geometry_before_and_across_a_recovery() {
    auto poses = track({10, 12, 15, 75, 76});
    poses.orientations[3] = glm::mat3(glm::vec3(0, 0, -1), glm::vec3(0, 1, 0), glm::vec3(1, 0, 0));
    poses.no_contact[3] = 1;
    ReviewActor actor(poses);
    const auto& frame = actor.frame();
    require(frame.origin.z == 10.f && !frame.rig.placement,
            "The reset anchor published a board before any callback");
    actor.step(1.f, ahead, false, true);
    require(frame.cursor == 1.f && frame.pair.current == 0 && frame.pair.next == 1 &&
            frame.pair.fraction == 1.f && frame.origin.z == 12.f && frame.airborne &&
            frame.rig.placement == 1,
            "The first callback did not advance before sampling or used the destination contact byte");

    // Result ghosts use the same adjacent sampling across a position break;
    // v5 has no recovery flag to override the interval.
    actor.step(1.5f, ahead, false, true);
    require(frame.origin.z == 45.f && frame.velocity.z == 6000.f && !frame.airborne,
            "A position discontinuity incorrectly cut the result's geometry or contact interval");
    actor.step(-.25f, ahead, false, true);
    require(frame.origin.z == 30.f && frame.velocity.z == 6000.f && !frame.airborne,
            "Reversing into the same interval reversed its velocity or changed its contact byte");
    actor.step(-.25f, ahead, false, true);
    const auto body = replay_transform(poses, frame.pair, false);
    require(frame.pair.fraction == 0.f && frame.origin.z == 15.f &&
            frame.basis[0].x > .99f && body[0].z == -1.f && body[3].z == 15.f,
            "The zero-weight camera basis or visible body's destination orientation was replaced");
}

void only_legacy_tracks_end_at_zero_position() {
    const auto poses = track({10, 12, 0, 16, 30, 32});
    ReviewActor captured(poses), legacy(poses, ReviewTrack::legacy, false);
    require(!legacy.frame().visible, "The existing ghost's hidden latch was not retained at handoff");
    captured.step(1.f, ahead, false, false);
    legacy.step(1.f, ahead, false, false);
    captured.step(1.f, ahead, false, false);
    legacy.step(1.f, ahead, false, false);
    require(captured.frame().cursor == 2 && captured.frame().origin == glm::vec3(0),
            "A genuine capture at the origin was treated as an end marker");
    require(legacy.frame().cursor == 1 && legacy.frame().pair.current == 4 && legacy.frame().pair.fraction == -3 &&
            legacy.frame().origin.z == 24, "Legacy zero marker did not redirect the held signed pair");

    // An early zero marker redirects a secondary to the far tail. The
    // independently rounded geometry weights can put it outside the cone
    // even when the corresponding animation origin is still inside.
    auto long_track = track({10, 12, 0});
    long_track.points.resize(16387);
    long_track.orientations.resize(16387, glm::mat3(1.f));
    long_track.cant_angles.resize(16387);
    long_track.no_contact.resize(16387);
    long_track.points[16385].x = 4096.f;
    long_track.points[16386].x = 4096.0625f;
    ReviewActor held(long_track, ReviewTrack::legacy);
    const RecoveryView along_x{{3072, 0, 0}, {1, 0, 0}, 200};
    held.step(0x1.0048p+0f, along_x, false, false);
    held.step(1.f, along_x, false, false);
    require(held.frame().origin.x == 3068 && !held.frame().visible,
            "The secondary ghost was culled against the rounded animation origin");
}

void visibility_and_helper_publication() {
    const auto poses = track({10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23});
    ReviewActor actor(poses);
    actor.step(1.f, ahead, false, true);
    const auto& frame = actor.frame();
    require(frame.rig.helpers == 1 && frame.rig.placement == 1 && !frame.board_before.placement,
            "A fresh actor inherited a live board instead of publishing its first destination");
    actor.step(1.f, behind, false, true);
    require(frame.visible_before && !frame.visible && frame.helpers_before == 1 && frame.board_before.placement == 1 &&
            frame.rig.helpers == 1 && frame.rig.placement == 3,
            "The cone edge lost old trail inputs or froze the board's placement");
    actor.reset();
    require(!frame.helpers && frame.rig.helpers == 1 && frame.rig.placement == 3,
            "Immediate rewind retained stale information-skin helpers or reset the published board");
    actor.step(0.f, behind, false, true);
    require(!frame.visible_before && !frame.helpers_before && frame.board_before.placement == 3 &&
            frame.board_before.helpers == 1 && frame.rig.placement == 1 && !frame.rig.helpers,
            "A warm reset discarded the old board or gave neutral effects its old helper pose");
    actor.step(2.f, ahead, false, true);
    require(!frame.visible_before && frame.visible && frame.rig.helpers == 3,
            "Showing the reset actor did not refresh helpers on its first accepted dispatch");

    ReviewActor head(poses);
    for (int i = 0; i < 8; ++i) head.step(1.f, ahead, true, true);
    head.step(1.f, ahead, false, true);
    require(head.frame().rig.helpers == 1, "Changing view sampled helpers before the old phase ended");
    head.step(1.f, ahead, false, true);
    require(head.frame().rig.helpers == 11,
            "Leaving head view did not reset past-threshold cadence at the next visible update");

    ReviewActor returning(poses);
    for (int i = 0; i < 8; ++i) returning.step(1.f, ahead, true, true);
    returning.step(1.f, behind, true, true);
    returning.step(1.f, ahead, true, true);
    require(!returning.frame().visible_before && returning.frame().visible && returning.frame().rig.helpers == 1,
            "Cone re-entry sampled new helpers before spending the held phase");
    returning.step(1.f, ahead, true, true);
    require(returning.frame().rig.helpers == 11,
            "First-person cone re-entry retained the ten-tick helper cadence after showing the model");
}
} // namespace

int main() try {
    actors_have_distinct_boundaries();
    samples_geometry_before_and_across_a_recovery();
    only_legacy_tracks_end_at_zero_position();
    visibility_and_helper_publication();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
