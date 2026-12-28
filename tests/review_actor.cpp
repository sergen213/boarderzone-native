#include "review_actor.hpp"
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
}
} // namespace

int main() try {
    actors_have_distinct_boundaries();
    only_legacy_tracks_end_at_zero_position();
    visibility_and_helper_publication();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
