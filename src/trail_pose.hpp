#pragma once

#include "recorded_rig.hpp"
#include <array>
#include <cstddef>
#include <glm/vec3.hpp>

namespace boarder {
class LiveRide;
class PoseSampler;
struct BoardFrame;
struct ReplayAnimation;
struct ReplayPair;
struct ReviewFrame;
struct Trajectory;

struct TrailPose {
    glm::vec3 left_hand, left_elbow, right_hand, right_elbow, body;
};

class TrailPoseSampler {
public:
    explicit TrailPoseSampler(const PoseSampler& rig);

    TrailPose live(const LiveRide& ride) const;
    TrailPose placed(const ReplayAnimation& helpers, glm::vec3 origin, const glm::mat3& basis) const;
    // The standalone viewer reconstructs effects at integral DAT ticks,
    // with no observer-cone history. This lookup also works after a seek.
    TrailPose recorded(const Trajectory& recording, std::size_t index);
    // In a race, emit from current Geometry and the preceding publication
    // before applying the cone result and publishing the next board.
    TrailPose recorded(const Trajectory& recording, ReplayPair pair, glm::vec3 origin);
    TrailPose review(const ReviewFrame& frame);
    BoardFrame published_board(const Trajectory& recording) const;
    const RecordedRig& published_rig() const { return publication_.rig; }
    void publish(ReplayPair pair, bool visible) { publication_.publish(pair, visible); }
    void reset(bool same_actor);

private:
    using Points = std::array<glm::vec3, 4>;
    TrailPose recorded_pose(const Trajectory& recording, ReplayPair pair, glm::vec3 origin,
                            std::optional<std::size_t> helpers);
    const Points& helper_points(std::optional<std::size_t> helpers);

    const PoseSampler& rig_;
    std::array<unsigned, 4> handles_;
    Points cached_points_;
    const ReplayAnimation* cached_animation_ = nullptr;
    RecordedPublication publication_;
};
} // namespace boarder
