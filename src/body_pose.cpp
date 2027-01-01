#include "body_pose.hpp"

#include "installation.hpp"
#include "pose.hpp"
#include "replay_clock.hpp"
#include "replay_transform.hpp"
#include "ride_surface.hpp"
#include <algorithm>
#include <glm/geometric.hpp>

namespace boarder {
BodyPose pose_body(PoseSampler& rig, const glm::mat4& placement, glm::vec2 half_extent, const HeightField& grid,
                   bool grounded) {
    const auto deck = placement * rig.composed_deck();
    BodyPose pose{rig.body_capsules(placement),
                  {glm::vec3(deck[3]), glm::vec3(deck[0]) * half_extent.x, glm::vec3(deck[2]) * half_extent.y}};
    if (!grounded) return pose;
    // RiderModel's deck clearance, on the same nine points as the deck's snow
    // support. +Y is down.
    float lift = 0;
    for (const auto probe : {glm::vec2{0, 0}, {0, 1}, {0, -1}, {1, 0}, {-1, 0},
                             {.7f, .7f}, {-.7f, .7f}, {.7f, -.7f}, {-.7f, -.7f}}) {
        const auto p = pose.deck.center + pose.deck.across * probe.x + pose.deck.along * probe.y;
        if (p.x < 0 || p.z < 0 || p.x > grid.columns * grid.spacing || p.z > grid.rows * grid.spacing) continue;
        lift = std::max(lift, p.y - float(ride_surface_height(grid, p.x, p.z)));
    }
    pose.deck.center.y -= lift;
    for (auto& capsule : pose.capsules) {
        capsule.from.y -= lift;
        capsule.to.y -= lift;
    }
    return pose;
}

std::optional<RiderBodyTick> BodySweep::next(const std::optional<BodyPose>& pose) {
    if (!pose) {
        last_.reset();
        return std::nullopt;
    }
    const auto torso = unsigned(BodyPart::torso);
    const auto& now = pose->capsules;
    const bool continuous = last_ && glm::distance(now[torso].from, (*last_)[torso].from) < 1.f;
    const RiderBodyTick body{now, continuous ? *last_ : now, continuous, pose->deck};
    last_ = now;
    return body;
}

RiderBodyTick RecordedBody::tick(std::size_t tick) {
    const auto count = path_->points.size();
    while (poses_.size() <= tick) {
        const auto sample = poses_.size();
        const auto pair = smooth_ ? named_pair(count, double(sample)) : replay_pair(count, double(sample));
        rig_->sample_replay(pair, std::nullopt);
        poses_.push_back(pose_body(*rig_, replay_transform(*path_, pair, smooth_), half_extent_, *grid_,
                                   !path_->no_contact.at(sample)));
    }
    const auto& now = poses_[tick];
    return {now.capsules, tick ? poses_[tick - 1].capsules : now.capsules,
            tick && !recording_cut(path_->points, tick - 1), now.deck};
}
} // namespace boarder
