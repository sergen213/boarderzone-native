#include "trail_pose.hpp"
#include "live_ride.hpp"
#include "pose.hpp"
#include "replay_clock.hpp"
#include "replay_transform.hpp"
#include "review_actor.hpp"
#include "ride_objects.hpp"

namespace boarder {
namespace {
constexpr unsigned helper_period = 4;

TrailPose place(const std::array<glm::vec3, 4>& points, glm::vec3 origin, const glm::mat3& basis) {
    // G 10087d00 calls HTL 100021d0 with the geometry origin and basis.
    // Accumulate products and translation before narrowing the world point.
    const glm::dmat3 rotation(basis);
    const glm::dvec3 translation(origin);
    const auto world = [&](glm::vec3 point) {
        return glm::vec3(rotation * glm::dvec3(point) + translation);
    };
    return {world(points[0]), world(points[1]), world(points[2]), world(points[3]), origin};
}
} // namespace

TrailPoseSampler::TrailPoseSampler(const PoseSampler& rig)
    : rig_(rig), handles_{rig.info_point("point_lhand"), rig.info_point("point_lelbow"),
                          rig.info_point("point_rhand"), rig.info_point("point_relbow")} {}

TrailPose TrailPoseSampler::live(const LiveRide& ride) const {
    // t=1 uses the captured origin but the preceding physics basis. The
    // local helpers are the last phase-zero sample, reflected before IK.
    return placed(ride.foot_animation(), ride.geometry_position(), ride.camera_rotation());
}

TrailPose TrailPoseSampler::placed(const ReplayAnimation& helpers, glm::vec3 origin, const glm::mat3& basis) const {
    // The network actor updates the held clip in place; its address is
    // not a cache key like a sample in an immutable recording.
    Points points;
    rig_.info_points(handles_, points, helpers);
    return place(points, origin, basis);
}

const TrailPoseSampler::Points& TrailPoseSampler::helper_points(std::optional<std::size_t> helpers) {
    const auto& animation = rig_.helper_animation(helpers);
    if (cached_animation_ != &animation) {
        rig_.info_points(handles_, cached_points_, animation);
        cached_animation_ = &animation;
    }
    return cached_points_;
}

TrailPose TrailPoseSampler::recorded_pose(const Trajectory& recording, ReplayPair pair, glm::vec3 origin,
                                          std::optional<std::size_t> helpers) {
    // G 1009f070 corrects the Geometry basis even at a segment endpoint.
    const auto& axes = recording.orientations;
    const auto basis = interpolate_replay_basis(axes[pair.current], axes[pair.next], pair.fraction);
    return place(helper_points(helpers), origin, basis);
}

TrailPose TrailPoseSampler::review(const ReviewFrame& frame) {
    return place(helper_points(frame.helpers_before), frame.origin, frame.basis);
}

TrailPose TrailPoseSampler::recorded(const Trajectory& recording, std::size_t index) {
    const auto count = recording.points.size();
    const auto pair = replay_pair(count, index);
    const auto& point = recording.points[index];
    return recorded_pose(recording, pair, {point.x, point.y, point.z}, RecordedRig::before(count, index).helpers);
}

TrailPose TrailPoseSampler::recorded(const Trajectory& recording, ReplayPair pair, glm::vec3 origin) {
    return recorded_pose(recording, pair, origin, held_helpers_);
}

BoardFrame TrailPoseSampler::published_board(const Trajectory& recording) const {
    return rig_.published_board(recording, published_);
}

void TrailPoseSampler::publish(ReplayPair pair, bool visible) {
    // G 1008024c/65: a rejected cone freezes the helper clock, not
    // the board's destination placement or stance.
    if (visible) {
        if (helper_phase_ == 0) held_helpers_ = pair.next;
        helper_phase_ = (helper_phase_ + 1) % helper_period;
    }
    published_ = {held_helpers_, pair.next};
}

void TrailPoseSampler::reset(bool same_actor) {
    // G 1008dc40 resets the information skin, not the published board.
    cached_animation_ = nullptr;
    held_helpers_.reset();
    helper_phase_ = 0;
    if (!same_actor) published_ = {};
}
} // namespace boarder
