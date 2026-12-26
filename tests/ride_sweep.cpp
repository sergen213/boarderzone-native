#include "ride_sweep.hpp"
#include <stdexcept>

using namespace boarder;

int main() {
    constexpr RideBasis identity{1,0,0,0,1,0,0,0,1};
    const SweepHit hits[]{{.05f, {0,0,2}, {}, {"tree_crash.au"}}, {1, {0,0,-1}, {}}, {.8f, {0,0,-1}, {}},
                          {.2f, {0,0,-2}, {0,2,0}, {"rock.au"}}, {.2f, {-1,0,0}, {}, {"plank.au"}}};
    RideBody start{{}, {0,0,20}, {}, identity, identity, .5f};
    RideBody trial = start;
    RideVelocity velocity = integrate_body(trial, {}, .01f);
    const auto* selected = first_sweep_hit(velocity.linear, hits);
    if (selected != &hits[3] || selected->collision_sound.file != "rock.au" || first_sweep_hit(velocity.linear, {hits, 2}))
        throw std::runtime_error("Wrong approaching face or tie order");
    const auto impact = sweep_impact(trial, velocity.linear, *selected, 2);
    if (impact.impulse.z > -23.f || impact.impulse.z < -23.2f || impact.local_velocity_change.z != impact.impulse.z / 2)
        throw std::runtime_error("Wrong normal response");
    auto previous = start;
    const auto early = reintegrate_sweep(trial, velocity, previous, *selected, impact.impulse, {}, {}, 2);
    if (early.seconds != .012f || previous.position != start.position || trial.position.z >= 0 ||
        trial.angular_momentum != glm::vec3(0) || velocity.linear.z < -.25f)
        throw std::runtime_error("Immediate response must rewind, suppress vertical lever and damp rebound");
    previous = start;
    trial = start;
    velocity = integrate_body(trial, {}, .01f);
    GroundControls fall{};
    fall.falling = true;
    const auto late = reintegrate_sweep(trial, velocity, previous, {.8f, {0,0,-1}, {0,2,0}}, impact.impulse, fall, {}, 2);
    if (late.seconds < .00699f || late.seconds > .00701f || previous.position.z < .049f ||
        previous.position.z > .051f || trial.angular_momentum.x >= 0 || trial.position.z >= previous.position.z)
        throw std::runtime_error("Late collision must advance to the hit and retain the falling rider's lever");
}
