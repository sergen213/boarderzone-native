#pragma once
#include "board_contact.hpp"
#include "jump_charge.hpp"

namespace boarder {
struct RiderConfig;
struct HalfpipeRide;
class TrickTracker;
struct RideEvent {
    HalfpipeRide* pipe = nullptr;
    TrickTracker* tricks = nullptr;
    bool reversed = false, grabbing = false;
};
float forward_projection(const RideBasis& rotation, glm::vec3 velocity);

struct RideFinishTuning {
    JumpTuning jump;
    float mass, move_up, spin_scale, flip_scale;
};
RideFinishTuning read_ride_finish_tuning(const RiderConfig& config);

struct RideJump {
    // Controls +7c stays set on the transfer tick. With JumpCharge, use
    // pending > 0 || pulse > 0 after step(), not the animation state.
    bool moving;
    float pulse, spin, flip; // controls +80, +64, +68
};

struct RideFinish {
    glm::vec3 smoothed_acceleration{}; // +42c, reset to zero at the start
    float speed = 0; // +394
    float clearance = 0, previous_clearance = 0; // +398, +39c, at the body origin
    float support_force = 0, acceleration = 0; // +3a0, +3a4
    bool no_contact = true;
    // G 100980b7 / 10098170 clear both snapshots on start and recovery.
    glm::vec3 published_velocity{}; // +37c
    glm::vec3 published_angular_velocity{}; // +388, before the next tick's momentum cap takes effect
};

// G 1009b44e–1009baee, after any scenery separation. Pass the last integrated
// previous position (+328), not necessarily the tick start. Velocity becomes
// the +37c/+388 output. Retain state between ticks for clearance and jump load.
void finish_ride(RideBody& body, RideVelocity& velocity, glm::vec3& previous_position, RideFinish& state,
                 const HeightField& terrain, const BoardContact& contact, const RideFinishTuning& tuning,
                 RideJump jump, RideEvent event = {});
} // namespace boarder
