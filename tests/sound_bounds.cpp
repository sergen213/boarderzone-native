#include "sound_bounds.hpp"
#include "sound_cells.hpp"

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

auto leaf_of(glm::vec3 position) {
    const auto cells = boarder::rider_sound_cells(position);
    check(cells.count == 1, "Interior rider did not address a single leaf");
    return cells.ids[0];
}

void indexed_cells() {
    // This rider crosses three faces. Each eye box ends or starts
    // exactly on those faces and must visit just the stated corner.
    const glm::vec3 split{0, 5.5f, 0};
    const auto cells = boarder::rider_sound_cells(split);
    for (float x : {-1.f, 1.f}) {
        for (float y : {-1.f, 1.f}) {
            for (float z : {-1.f, 1.f}) {
                const glm::vec3 side{x, y, z};
                const auto expected = leaf_of(split + side * 8.f);
                const auto eye = split + side * 100.f;
                unsigned hits = 0;
                for (unsigned i = 0; i < cells.count; ++i) {
                    if (!boarder::sound_cell_order(cells.ids[i], eye)) continue;
                    check(cells.ids[i] == expected, "Query crossed an exact leaf face");
                    ++hits;
                }
                check(hits == 1, "Rider's corner leaf was missing or repeated");
            }
        }
    }

    const auto reaches_left = [](float x) {
        const auto indexed = boarder::rider_sound_cells({x, 10, 8});
        for (unsigned i = 0; i < indexed.count; ++i)
            if (boarder::sound_cell_order(indexed.ids[i], {-100, 10, 8})) return true;
        return false;
    };
    check(!reaches_left(2.f), "Source touching the root split entered the left leaf");
    check(reaches_left(std::nextafter(2.f, 0.f)), "Index missed a one-ULP source overlap");

    const auto edge = leaf_of({8, 6001, 8});
    check(boarder::sound_cell_order(edge, {8, 6099, 8}).has_value(), "Query missed a clipped top leaf");
    check(!boarder::sound_cell_order(edge, {8, 6100, 8}), "Query touching the scene ceiling entered it");
}

void leaf_priority() {
    const auto order = [](float x, float eye_x) {
        const auto key = boarder::sound_cell_order(leaf_of({x, 10, 8}), {eye_x, 10, 8});
        check(key.has_value(), "Priority fixture missed a visited leaf");
        return *key;
    };
    check(order(-8, 0) < order(8, 0), "Partial root did not defer children in LIFO order");
    check(order(88, -10) < order(72, -10), "Leaf siblings of a partial parent were not visited in octant order");
    // The eye's upper face at X=96 exactly covers their common parent.
    check(order(72, -4) < order(88, -4), "Exact subtree enclosure did not reverse the leaf siblings");
    check(order(88, 110) < order(40, 110), "Deferred child ran before a wholly covered sibling");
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
    indexed_cells();
    leaf_priority();
    scene_limits();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
