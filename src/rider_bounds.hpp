#pragma once
#include "ride_objects.hpp"

namespace boarder {
class RemoteRider;
// The board frame is the current animated pose, not the scenery sweep hull.
bool riders_overlap(const RideBody& first, const BoardFrame& first_board,
                    const RideBody& second, const BoardFrame& second_board);
bool riders_overlap(const RideBody& local, const BoardFrame& board, const RemoteRider& remote, unsigned lane);
} // namespace boarder
