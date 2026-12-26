#include "remote_rider.hpp"
#include "pose.hpp"
#include "remote_pose.hpp"
#include "remote_rotation.hpp"
#include "rival_pilot.hpp"

namespace boarder {
void RemoteRider::receive(unsigned tick, glm::vec3 origin, const RideBasis& rotation, const ReplayAnimation& animation,
                          unsigned generation, bool airborne, PoseSampler& sampler) {
    // G 10083070 reads +68 from the last received sample, not a blend.
    airborne_ = airborne;
    // G 10122119 sends the low two bits of the reset counter. G 10083359
    // discards BOTH timestamps, including the first sample after a warp.
    generation &= 3;
    if (generation_ && *generation_ != generation) {
        motion_ = {};
        observers_ = {};
        generation_.reset();
        ++resets_;
    } else {
        generation_ = generation;
        motion_.receive(tick, origin);
    }
    older_ = newer_;
    newer_ = remote_rotation_sample(rotation);
    body_.position = origin;
    body_.rotation = newer_;
    // G 10083295 takes the latest clips without temporal interpolation.
    // Evaluate their local helpers once; observers latch them independently.
    const auto pose = remote_pose_sample(animation);
    helpers_ = sampler.sample_feet(pose);
    reversed_ = pose.flip_output_z;
    board_offset_ = sampler.board_offset();
}

void RemoteRider::step() {
    if (!ready()) return;
    motion_.step();
    body_.position = motion_.position();
    body_.rotation = remote_rotation(older_, newer_, motion_.weight());
}

void RemoteRider::observe(unsigned lane, const RecoveryView& view) {
    // G 10082e89..10082eea: an off-camera model keeps its helpers AND its
    // phase. A missing pair always takes the full path, starting at phase 0.
    if (ready() && !view.in_cone(body_.position, 2.f)) return;
    auto& observer = observers_[lane];
    if (observer.phase == 0) observer.helpers = helpers_;
    observer.phase = (observer.phase + 1) % 4;
}

BoardFrame RemoteRider::board(unsigned lane) const {
    // G 1008d6c0 and 1008d6e0 both place the board with the current basis
    // and flip, even if the cached feet are from an earlier network pose.
    return board_frame(body_, observers_[lane].helpers, board_offset_, reversed_);
}
} // namespace boarder
