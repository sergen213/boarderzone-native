#include "ride_balance.hpp"
#include "downhill.hpp"

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;

void check(bool condition, const char* reason) {
    if (!condition) throw std::logic_error(reason);
}

void prediction() {
    HeightField terrain{10, 10, 1, {}};
    for (int z = 0; z < 10; ++z)
        for (int x = 0; x < 10; ++x)
            terrain.heights.push_back(float(2 * (4 - x) + (4 - z)));

    RideBalance balance;
    RideFinish motion;
    const RideBalanceTuning tuning{.5f, .8f, 8};
    motion.clearance = 8;
    // The projection reaches (5, 5) where the height is zero. Half gravity,
    // dropping the offset, or sampling the unadvanced point misses the plane.
    motion.published_velocity = {4, 0, 2};
    update_ride_balance(balance, tuning, terrain, {3, -3, 4}, motion);
    const auto target = balance.target;
    check(balance.ready && std::abs(target.x - 2 / std::sqrt(6.f)) < 1e-5f &&
          std::abs(target.y - 1 / std::sqrt(6.f)) < 1e-5f && std::abs(target.z - target.y) < 1e-5f,
          "predict the downward normal at the inclusive start height");

    motion.published_velocity.y = -1;
    update_ride_balance(balance, tuning, terrain, {3, -3, 4}, motion);
    check(!balance.ready && balance.target == target, "a prediction miss must retain the previous normal");
    motion.clearance = motion.previous_clearance = 1;
    update_ride_balance(balance, tuning, terrain, {5, -1, 5}, motion);
    check(!balance.ready && balance.target == target, "level clearance does not count as descent");
    motion.previous_clearance = 2;
    update_ride_balance(balance, tuning, terrain, {5, -1, 5}, motion);
    check(balance.ready && balance.target == target, "low descent changes readiness but not the normal");
    motion.no_contact = false;
    update_ride_balance(balance, tuning, terrain, {5, 0, 5}, motion);
    check(balance.ready && balance.target == glm::vec3(0, 1, 0), "contact resets the target");
}

void published_motion() {
    // At z=4 the snow is flat. Projecting a 4 m/s launch reaches the
    // lower shelf at z=6; projecting the braked 2 m/s falls short of it.
    HeightField terrain{8, 8, 1, std::vector<float>(8 * 5, 0)};
    terrain.heights.resize(8 * 8, 1);
    const auto start = start_body(terrain, {{4, 0, 4}, {0, 0, 1}}, {50, 4, 3});
    auto rider = start_downhill(terrain, start);
    const RideBalanceTuning tuning{.5f, .8f, 2.8f};
    RideBalance balance;
    update_ride_balance(balance, tuning, terrain, rider.body.position, rider.motion);
    check(balance.ready, "start projected the launch velocity before the first finish");

    auto previous = rider.body.position;
    finish_ride(rider.body, rider.velocity, previous, rider.motion, terrain, {}, {{}, 50, 0, 0, 0}, {});
    rider.velocity.linear.z = 2;
    update_ride_balance(balance, tuning, terrain, rider.body.position, rider.motion);
    check(!balance.ready, "braking changed the preceding finish's landing prediction");
}

void grazing() {
    const HeightField terrain{8, 8, 1, std::vector<float>(64, 0)};
    RideBalance balance;
    RideFinish motion;
    motion.clearance = 9.81f;
    update_ride_balance(balance, {1, 0, 2}, terrain, {4, -9.81f, 4}, motion);
    check(!balance.ready, "prediction must pass strictly beyond the terrain");
    // A quarter ULP vanishes in the first translation, before gravity cancels Y.
    motion.published_velocity.y = 0x1p-22f;
    update_ride_balance(balance, {1, 0, 2}, terrain, {4, -9.81f, 4}, motion);
    check(!balance.ready, "combined velocity and gravity before storing the translated position");
}
} // namespace

int main() try {
    prediction();
    published_motion();
    grazing();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
