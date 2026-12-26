#pragma once
#include "ride_finish.hpp"

namespace boarder {
struct RiderConfig;
struct RideBalanceTuning {
    float reacting_time, prediction_offset, start_height;
};
RideBalanceTuning read_ride_balance_tuning(const RiderConfig& config);

struct RideBalance {
    glm::vec3 target{0, 1, 0};
    bool ready = false;
};

// Before control dispatch, with the previous finish's position and motion.
// Supply ready to the dispatcher, target to the normal-course airborne response.
void update_ride_balance(RideBalance& balance, const RideBalanceTuning& tuning, const HeightField& terrain,
                         glm::vec3 position, const RideFinish& motion);
} // namespace boarder
