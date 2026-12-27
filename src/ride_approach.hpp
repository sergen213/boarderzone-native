#pragma once
#include <cmath>

namespace boarder {
// G US 100d2eb0 / EU 100d2e10. The x87 subtraction stays unrounded
// through the step comparison. Snap on equality in either direction.
inline void approach(float& value, float target, float step) {
    const double difference = double(target) - value;
    if (std::abs(difference) <= step) value = target;
    else value += difference > 0 ? step : -step;
}
} // namespace boarder
