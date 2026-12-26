#include "ride_map.hpp"
#include <cmath>
#include <stdexcept>

namespace {
using boarder::RideMap;

void check(bool ok, const char* message) {
    if (!ok) throw std::logic_error(message);
}

bool near(glm::vec2 actual, glm::vec2 expected) {
    return std::abs(actual.x - expected.x) < .0001f && std::abs(actual.y - expected.y) < .0001f;
}

void projection() {
    const auto map = RideMap::Layout::make({64, 128}, 2.5f, {.875f, .75f}, .75f, .0625f);
    const auto start = map.marker({0, {0, 45, 0}, {0, -20, 0}});
    check(near(start.center, {-256, -96}), "Map origin isn't the lower left");
    check(near(start.across, {-32, 0}) && near(start.down, {0, 32}), "Vertical fall should face +Z");
    const auto edge = map.marker({7, {157.5f, -60, 317.5f}, {3, 99, 4}});
    check(near(edge.center, {-67, -477}), "Last sample should be one cell inside map bounds");
    check(near(edge.across, {-25.6f, -19.2f}) && near(edge.down, {-19.2f, 25.6f}),
          "Wrong board UV orientation or vertical speed affected heading");
    const auto wide = RideMap::Layout::make({256, 64}, .5f, {.875f, .75f}, .75f, .0625f);
    const auto outside = wide.marker({2, {-1, 0, 33}, {-1, 0, 0}});
    check(near(outside.center, {-451, -195}), "Wide map projection clamped to texture");
    check(near(outside.across, {0, 32}) && near(outside.down, {32, 0}), "Negative X heading reversed");
}

void threshold() {
    const auto map = RideMap::Layout::make({64, 64}, 1, {.95f, .95f}, .75f, .0625f);
    const auto slow = map.marker({0, {}, {0x1p-12f, 0, -0x1p-12f}});
    check(near(slow.down, {0, 32}), "Exactly epsilon squared speed must fall back to +Z");
    const auto moving = map.marker({0, {}, {0x1p-12f, 0, -0x1.000002p-12f}});
    check(near(moving.down, {-22.627416f, -22.62742f}), "First moving diagonal was lost");
}

void fit() {
    const auto map = RideMap::Layout::make({128, 128}, 1, {.95f, .95f}, .75f, .05f);
    check(map.fit(1920, 768, 1, 144) == 1, "Wide screen changed map proportions");
    const auto corner = map.marker({0, {0, 0, 128}, {1, 0, 1}});
    const float top = corner.center.y + .5f * (corner.across.y - corner.down.y);
    const float left = corner.center.x + .5f * (corner.across.x + corner.down.x);
    check(std::abs(768 + top * map.fit(1024, 768, 1, 400) - 400) < .0001f,
          "Rotated marker overlaps clock");
    check(std::abs(640 + left * map.fit(640, 960, 1, 144) - 320) < .0001f,
          "Portrait map intrudes into left HUD");
    check(map.fit(640, 480, 2, 260) == 0, "Exhausted vertical space inverted map");
}
} // namespace

int main() {
    projection();
    threshold();
    fit();
}
