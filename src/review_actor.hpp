#pragma once

#include "recorded_rig.hpp"

namespace boarder {
struct RecoveryView;

struct ReviewFrame {
    const Trajectory& path;
    ReplayPair pair{};
    float cursor = 0;
    glm::vec3 origin{}, velocity{};
    glm::mat3 basis{1}; // Geometry; display skin uses the destination orientation.
    float cant = 0;
    bool airborne = false;
    bool visible = true;
    RecordedRig rig{}; // Published board and the helpers used to place it.
    RecordedRig board_before{};
    std::optional<std::size_t> helpers_before{}; // Raw information skin, reset separately from the board.
    bool visible_before = true;
};

enum class ReviewTrack { captured, legacy };
enum class ReviewStep { advanced, rewind, stop };

// A playback actor borrows one nonempty, fully populated motion path. Its
// cursor, cone and helper history belong to this actor, not to the path.
class ReviewActor {
public:
    explicit ReviewActor(const Trajectory& path, ReviewTrack track = ReviewTrack::captured, bool visible = true);
    const ReviewFrame& frame() const { return frame_; }
    // The host handles rewind by resetting all actors and completing this
    // callback at rate zero. A stop already publishes this actor at zero.
    ReviewStep step(float rate, const RecoveryView& observer, bool first_person, bool primary);
    void reset(); // Warm rewind; leave the current cone latch and published board intact.

private:
    void select(float cursor, ReplayPair pair);

    ReviewFrame frame_;
    ReviewTrack track_;
    std::optional<std::size_t> helpers_;
    unsigned phase_ = 0;
};
} // namespace boarder
