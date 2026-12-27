#include "sound_bounds.hpp"

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using boarder::placement_in_sound_range;
using boarder::rider_in_sound_range;

void check(bool condition, const char* reason) {
    if (!condition) throw std::logic_error(reason);
}

void shared_cells() {
    const glm::vec3 eye{0, 0, 0};
    // The query reaches the cells ending at x=112, y=104.09375 and z=-112.
    check(rider_in_sound_range(eye, {113, 106, -113}), "missed a shared corner leaf");
    check(!rider_in_sound_range(eye, {114, 0, 0}), "rider touching the next X cell selected");
    check(rider_in_sound_range(eye, {std::nextafter(114.f, 0.f), 0, 0}), "missed a thin X overlap");
    check(!rider_in_sound_range(eye, {0, 106.09375f, 0}), "wrong vertical subdivision");
    check(!rider_in_sound_range(eye, {0, 0, -114}), "negative Z cell included its far face");
}

void placement_cells() {
    const glm::vec3 eye{};
    check(placement_in_sound_range(eye, {112.05f, 104.15f, -112.05f}), "missed placement crossing a leaf corner");
    check(!placement_in_sound_range(eye, {112.1f, 0, 0}), "placement touching a leaf was selected");
    check(!placement_in_sound_range(eye, {0, 104.25f, 0}), "placement used rider radius on Y");
    check(!placement_in_sound_range(eye, {0, 0, -112.25f}), "placement used rider radius on Z");
    check(!placement_in_sound_range({-100, 0, 0}, {.1f, 0, 0}), "touch at the root split counted as overlap");
    check(placement_in_sound_range({-100, 0, 0}, {std::nextafter(.1f, 0.f), 0, 0}),
          "missed a thin overlap across the root split");
}

void observer_faces() {
    const glm::vec3 rider{105, 0, 0};
    // At x=-4 the eye box ends exactly at 96, the rider's leaf starts there.
    check(!rider_in_sound_range({-4, 0, 0}, rider), "observer touching the leaf selected it");
    check(rider_in_sound_range({-3.999f, 0, 0}, rider), "observer entering the leaf missed it");
    check(!rider_in_sound_range({-100, 0, 0}, {2, 0, 0}), "root split tangency selected");
    check(rider_in_sound_range({-99, 0, 0}, {3, 0, 0}), "interior tangency in one leaf missed");
}

void scene_limits() {
    check(!rider_in_sound_range({4095, 0, 0}, {4098, 0, 0}), "outside rider inserted");
    check(!rider_in_sound_range({0, 6100, 0}, {0, 5999, 0}), "observer above the scene selected a rider");
    check(rider_in_sound_range({0, 6099, 0}, {0, 6001, 0}), "clipped top cell missed");
    check(!rider_in_sound_range({0, 0, -4196}, {0, 0, -4096}), "observer below scene selected a rider");
}
} // namespace

int main() try {
    shared_cells();
    placement_cells();
    observer_faces();
    scene_limits();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
