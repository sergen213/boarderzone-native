#pragma once

#include "replay_animation.hpp"

namespace boarder {
// Sample the sender's leg-corrected display frame at the precision seen by a remote rider.
ReplayAnimation remote_pose_sample(const ReplayAnimation& pose);
} // namespace boarder
