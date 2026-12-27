#include "ride_balance.hpp"
#include "rider_config.hpp"

namespace boarder {
RideBalanceTuning read_ride_balance_tuning(const RiderConfig& config) {
    const auto& general = config.general;
    return {rider_number(general, "landing_reacting_time", .5f), rider_number(general, "landing_prediction_offset", .8f),
            rider_number(general, "landing_start_height", 5)};
}

void update_ride_balance(RideBalance& balance, const RideBalanceTuning& tuning, const HeightField& terrain,
                         glm::vec3 position, const RideFinish& motion) {
    // G 10096ef0: contact resets the target regardless of stance. Airborne
    // dispatch can change readiness without overwriting the last target.
    if (!motion.no_contact) {
        balance = {{0, 1, 0}, true};
        return;
    }
    if (motion.clearance < tuning.start_height) {
        balance.ready = motion.previous_clearance > motion.clearance;
        return;
    }

    // G 10096df5: translate by +37c, not the live body velocity. HTL
    // 10002150 stores this vector before adding the full g*t² and offset.
    const double t = tuning.reacting_time;
    glm::vec3 predicted(glm::dvec3(position) + glm::dvec3(motion.published_velocity) * t);
    predicted.y += float(t * t * 9.81f + tuning.prediction_offset);
    balance.ready = ride_surface_height(terrain, predicted.x, predicted.z) < predicted.y;
    if (balance.ready) balance.target = -ride_surface_normal(terrain, predicted.x, predicted.z);
}
} // namespace boarder
