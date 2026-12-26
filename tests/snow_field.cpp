#include "snow_field.hpp"

#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;
using glm::vec3;
void require(bool condition, const char* reason) {
    if (!condition) throw std::runtime_error(reason);
}

void detail() {
    require(snowfall_count(10, .7f, 0) == 6 && snowfall_count(1, .5f, 0) == 0, "Detail rounded before truncation");
    require(snowfall_count(256, .5f, 0) == 128 && snowfall_count(256, .5f, 150) == 384,
            "Explicit density compounded the installed quality");
    require(snowfall_count(0, 1, 200) == 0 && snowfall_count(10000, 1, 200) == 16384, "Density limits");
    const vec3 color(.5f, .25f, 1);
    require(flake_illumination({3, 0, 4}, color, 12.5f, 5) == color * .5f, "Intensity or inclusive radius lost");
    require(flake_illumination({3, 0, 4}, color, 12.5f, 4.99f) == vec3(0), "Outside lamp radius");
    require(flake_illumination(vec3(0), color, 1, 10) == vec3(1), "Source coincidence must saturate");
}

void motion() {
    const HeightField flat{4, 4, 1, std::vector<float>(16, 0)};
    const vec3 box(32, 16, 32), forward(0, 0, 1), eye(0, 0, -16);
    SnowField field(flat, box, .5f, 257);
    field.paint(eye, forward, 0);
    const auto first = field.particles().front().position;
    require(first == vec3(6334.f / 1024 - 16, 18467.f / 2048 - 8, 41.f / 1024 - 16), "First Z/Y/X draw");
    field.paint(eye, forward, 1);
    require(field.particles()[0].position.y == -8, "Ground collision preserved excess fall");
    field.paint(eye, forward, 17);
    require(field.particles()[0].position.y == 0, "Large displacement triggered maintenance or got capped");
    field.paint(eye, forward, 19);
    require(field.particles()[0].position.y == 1, "Maintenance at accumulator equality");
    field.paint(eye, forward, 20);
    require(field.particles()[0].position.y == -8, "Maintenance after crossing one unit");
    field.paint(eye, forward, 0);
    require(field.particles()[0].position == first, "Restart kept the old snow stream");
    field.paint(eye + forward * 4.f, forward, 0);
    require(field.particles()[0].position == first, "Recenter at threshold equality");
    field.paint(eye + forward * 5.f, forward, 0);
    require(field.particles()[0].position == first + forward * 32.f, "Wrapped flake also collided with ground");
    field.paint(eye + vec3(0, 16, 5), forward, 0);
    const auto replaced = field.particles()[256].position;
    require(replaced.y >= 0 && replaced.y <= 8, "Tail batch did not use the terrain as its vertical limit");
    field.paint(eye + vec3(0, 16, 5), forward, 0);
    require(field.particles()[256].position == replaced, "Paused paint spent RNG");
}

void seek() {
    const HeightField flat{4, 4, 1, std::vector<float>(16, 0)};
    SnowField field(flat, {50, 40, 50}, .03f, 512);
    const vec3 eye(133, -6, 200), forward(0, 0, 1);
    field.seek(eye, forward, 343.25, -10);
    const auto original = field.particles()[301].position;
    field.seek(-eye, -forward, 605, 0);
    field.seek(eye, forward, 343.25, -10);
    require(field.particles()[301].position == original && original.y < 0, "Seek depended on the previous camera");
}
} // namespace

int main() {
    try { detail(); motion(); seek(); }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
