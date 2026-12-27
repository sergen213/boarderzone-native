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
    auto sideways = trial;
    sideways.rotation = {0,0,1, 0,1,0, -1,0,0};
    const auto oblique = sweep_impact(sideways, {1,2,10}, {.5f, {1,2,-3}, {}}, 3);
    if (oblique.impulse.z != -19.001514f || oblique.local_velocity_change != glm::vec3(6.333838f, 4.222559f, 2.1112795f))
        throw std::runtime_error("Oblique impact must retain normalized Z and use the trial orientation");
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

    // At fraction .3 the product minus 3 ms is still positive before
    // rounding. Even that tiny advance replaces the trial velocity.
    const glm::vec3 force[]{glm::vec3(0,0,2000)};
    const auto rebound = [&](float fraction) {
        RideBody rest{{}, {}, {}, identity, identity, .5f};
        auto moving = rest;
        auto speed = integrate_body(moving, force, .01f);
        reintegrate_sweep(moving, speed, rest, {fraction, {0,0,-1}, {}}, {0,0,-4}, {}, force, 2);
        return rest.momentum.z;
    };
    if (rebound(.2f) != -.8f || rebound(.3f) != -4.f)
        throw std::runtime_error("Only immediate rebounds use the trial speed for damping");
}
