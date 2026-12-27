#include "rider_bounds.hpp"
#include "remote_rider.hpp"

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;
constexpr RideBasis identity{1,0,0, 0,1,0, 0,0,1};

void check(bool condition, const char* reason) {
    if (!condition) throw std::logic_error(reason);
}

RideBody rider(float x) {
    RideBody body{};
    body.position = {x, 0, 0};
    body.rotation = identity;
    return body;
}

void broad_phase() {
    // Coincident boards isolate the body-center gate from the sphere tests.
    const BoardFrame shared{{1.3f, 1, 0}, identity};
    check(!riders_overlap(rider(0), shared, rider(2.605f), shared), "broad tangency counts as a hit");
    check(riders_overlap(rider(0), shared, rider(std::nextafter(2.605f, 0.f)), shared), "broad padding ignored");
}

void missing_remote_samples() {
    const RemoteRider remote{};
    // The unsampled pose is at the origin, inside the local contact spheres.
    const BoardFrame board{{0, 0, 0}, identity};
    check(!riders_overlap(rider(0), board, remote, 0), "unsampled remote became a collision obstacle");
}

void body_spheres() {
    const BoardFrame left{{0, 1, 0}, identity}, right{{1, 1, 0}, identity};
    check(!riders_overlap(rider(0), left, rider(.665f), right), "torso tangency counts as a hit");
    check(riders_overlap(rider(0), left, rider(std::nextafter(.665f, 0.f)), right), "missed torso contact");

    // Turn body Y onto world X. Only the +.5 and -.75 samples approach.
    auto first = rider(0), second = rider(1.714f);
    first.rotation = second.rotation = {0,1,0, -1,0,0, 0,0,1};
    check(riders_overlap(first, left, second, right), "body rotation ignored");
    second.position.x = 1.716f;
    check(!riders_overlap(first, left, second, right), "outer body spheres too large");
}

void animated_board() {
    const auto a = rider(0), b = rider(1.5f);
    const BoardFrame left{{0, 1, 0}, identity};
    BoardFrame right{{.385f, 1, 0}, identity};
    check(!riders_overlap(a, left, b, right), "board tangency counts as a hit");
    right.position.x = std::nextafter(.385f, 0.f);
    check(riders_overlap(a, left, b, right), "missed board padding");
    right = {{.904f, 1, .52f}, {0,0,1, 0,1,0, -1,0,0}};
    check(riders_overlap(a, left, b, right), "rotated tail missed opposite tip");
    right.position.x = .906f;
    check(!riders_overlap(a, left, b, right), "rotated tail too long");

    // The rotated tip reaches just past x=0. Storing .8*.52 before
    // translation, or rounding the distance to float, makes it tangent.
    constexpr float rounded_tip = .8f * .52f; // one float below .416f
    const BoardFrame tilted{{-rounded_tip, 1, 0}, {.6f,0,.8f, 0,1,0, -.8f,0,.6f}};
    right = {{.385f, 1, .312f - .52f}, identity};
    check(riders_overlap(a, tilted, b, right), "translated tip lost a grazing contact");
    right.position.x = std::nextafter(.385f, 1.f);
    check(!riders_overlap(a, tilted, b, right), "translated tip reached beyond board padding");
}

void mixed_spheres() {
    const auto first = rider(-1.5f);
    const BoardFrame left{{0, -.25f, -.175f}, identity}, right{{1, 1, 0}, identity};
    check(!riders_overlap(first, left, rider(.525f), right), "mixed radius rounded too late");
    const auto second = rider(std::nextafter(.525f, 0.f));
    check(riders_overlap(first, left, second, right), "inner board sample missed torso");
    check(riders_overlap(second, right, first, left), "torso missed inner board sample");
    const BoardFrame lower{{0, .15f, .175f}, identity};
    check(riders_overlap(first, lower, rider(.424f), right), "opposite inner sample missed lower body");
    check(!riders_overlap(first, lower, rider(.426f), right), "lower body used torso radius");
}
} // namespace

int main() try {
    broad_phase();
    missing_remote_samples();
    body_spheres();
    animated_board();
    mixed_spheres();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
