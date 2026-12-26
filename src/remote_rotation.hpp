#pragma once

#include "movement.hpp"

namespace boarder {
// Local reconstruction of a received rotation, before frame interpolation.
RideBasis remote_rotation_sample(const RideBasis& rotation);

// Weight belongs to the newer decoded sample and can extrapolate past it.
RideBasis remote_rotation(const RideBasis& older, const RideBasis& newer, float weight);
} // namespace boarder
