#pragma once
#include "rider_body.hpp"
#include "trajectory.hpp"
#include <glm/mat4x4.hpp>
#include <optional>
#include <vector>

namespace boarder {
class PoseSampler;

// A rider's capsules and deck at one tick, as drawn.
struct BodyPose {
    BodyCapsules capsules;
    DeckOutline deck;
};
// Pose the capsules around the composed skeleton, drawn at placement. A
// grounded rider is raised like the model: no part of the deck under the ground.
BodyPose pose_body(PoseSampler& rig, const glm::mat4& placement, glm::vec2 half_extent, const HeightField& grid,
                   bool grounded);

// Sweeps a live rider's body from the tick before.
class BodySweep {
public:
    // No pose (hidden, respawning) gives no body and breaks the sweep, as
    // does a jump of a metre in one tick: that is a teleport.
    std::optional<RiderBodyTick> next(const std::optional<BodyPose>& pose);

private:
    std::optional<BodyCapsules> last_;
};

// One recorded rider's bodies, posed once per 100 Hz tick on first use.
// Seeks, track strokes and the snow on the rider all read these poses.
class RecordedBody {
public:
    RecordedBody(PoseSampler& rig, const Trajectory& path, bool smooth, const HeightField& grid,
                 glm::vec2 half_extent)
        : rig_(&rig), path_(&path), grid_(&grid), half_extent_(half_extent), smooth_(smooth) {}
    // Not continuous on the first tick and across edit cuts.
    RiderBodyTick tick(std::size_t tick);

private:
    PoseSampler* rig_;
    const Trajectory* path_;
    const HeightField* grid_;
    glm::vec2 half_extent_;
    bool smooth_;
    std::vector<BodyPose> poses_;
};
} // namespace boarder
