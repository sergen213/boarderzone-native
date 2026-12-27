#include "dazzle.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;

void lamp_textures() {
    const auto textures = dazzle_textures({});
    if (textures.glow != "testdata/flake.tga" || !textures.centre.empty() ||
        texture_precision(textures.glow_format, false) != TexturePrecision::rgb565)
        throw std::runtime_error("Missing lamp textures did not share the packed glow");
    const auto separate = dazzle_textures(parse_settings("light", R"(
        dazzle_texture_name = "glow.tga";
        dazzle_texture_format = "4444";
        dazzle_centre_texture_name = "bulb.tga";
    )"));
    if (separate.glow != "glow.tga" || separate.centre != "bulb.tga" ||
        texture_precision(separate.glow_format, false) != TexturePrecision::rgba4444 ||
        texture_precision(separate.centre_format, false) != TexturePrecision::rgb565)
        throw std::runtime_error("Centre texture inherited a glow format override");
}

void registration() {
    const auto carrier = [](float x, std::size_t first, std::size_t count) {
        return LampCarrier{{{x, 1, 1}, {x + .5f, 2, 2}}, first, count};
    };
    // The second placement has two meshes in different cells. Its first
    // light has no glow; the next is behind the camera but still registers.
    const std::array carriers{carrier(1, 0, 1), carrier(3, 1, 3), carrier(17, 1, 3), carrier(18, 4, 1)};
    std::array<CourseLamp, 5> lamps{};
    for (auto& lamp : lamps) lamp.halo.glow.scale = {1, 1};
    lamps[1].halo.glow.scale.y = 0;
    lamps[2].halo.position.z = 20;
    lamps[4].halo.position.z = -1;
    DazzleSelection selection;
    selection.load(3, carriers.size());
    const auto expect = [&](SceneryBounds cube, std::initializer_list<std::size_t> ids) {
        if (!std::ranges::equal(selection.select(cube, carriers, lamps), ids))
            throw std::runtime_error("Incorrect dazzle activation order");
    };
    // A partial query visits the upper X leaf first. A fully enclosed
    // subtree walks the other way, with placement order within a leaf.
    expect({{0, 0, 0}, {32, 2, 2}}, {2, 3, 4});
    expect({{0, -4096, 0}, {32, 6000, 32}}, {0, 2, 3});
    // Neither the old order nor the cap survives changing the cube.
    // Touching the x=16 boundary doesn't enable the next leaf.
    expect({{0, 0, 0}, {16, 2, 2}}, {0, 2, 3});
    expect({{16, 0, 0}, {32, 2, 2}}, {2, 3, 4});
    expect({{32, 0, 0}, {48, 2, 2}}, {});
    selection.load(5, carriers.size());
    expect({{0, 0, 0}, {32, 2, 2}}, {2, 3, 4, 0});
}

void angular_fade() {
    LampHalo halo;
    halo.glow = halo.centre = {{1, 1}, .25f, 2};
    halo.fade_start_squared = 16;
    halo.fade_end_squared = 20;
    // XYZ length 4, XYZW squared length 17: centre cosine .75.
    // A quarter-area cone squares 1/3 for the centre, 2/3 for the glow.
    const auto sizes = dazzle_sizes(halo, {0, 0, -4, 1});
    if (std::abs(sizes.glow - 4.f / 9) > 1e-6f || std::abs(sizes.centre - 1.f / 9) > 1e-6f)
        throw std::runtime_error("Dazzle fade or cone applied in the wrong space");
    halo.fade_start_squared = halo.fade_end_squared = 17;
    if (dazzle_sizes(halo, {0, 0, -4, 1}).centre != sizes.glow || dazzle_sizes(halo, {0, 0, -4.01f, 1}).centre != 0)
        throw std::runtime_error("Zero-width dazzle fade did not switch beyond its endpoint");
    if (dazzle_sizes(halo, {0, 0, 4, 1}).glow != 0)
        throw std::runtime_error("Dazzle behind the eye turned into a forward light");

    // Half a float step beyond the start, midway through a one-step ramp.
    // Rounding the squared distance early leaves the centre fully lit.
    halo.fade_end_squared = std::nextafter(17.f, 18.f);
    const auto halfway = dazzle_sizes(halo, {1.f / 1024, 0, -4, 1});
    if (halfway.centre != 0 || halfway.glow != sizes.glow)
        throw std::runtime_error("Dazzle centre missed its distance cutoff");

    // At this aperture, dividing by a rounded length loses the last
    // positive step of the cone response and drops the lamp entirely.
    halo.glow = {{1, 1}, .025658369f, .25f};
    const auto grazing = dazzle_sizes(halo, {1, 0, -3, 1});
    if (!(grazing.glow > .015f && grazing.glow < .016f))
        throw std::runtime_error("Dazzle dropped a grazing light");
}

void centre_marker() {
    const auto sample = [](glm::vec4 clip) {
        return dazzle_sample(clip, .3f, {20, 30, 101, 51}, glm::mat4(1));
    };
    const auto point = sample({0, 0, 1, 2});
    if (!point || std::abs(point->x - 2.f / 101) > 1e-6f || std::abs(point->y + 2.f / 51) > 1e-6f ||
        std::abs(point->z - .35f) > 1e-6f)
        throw std::runtime_error("Dazzle depth bias or odd viewport sample is misplaced");
    for (int axis = 0; axis < 3; ++axis) {
        for (float side : {-1.f, 1.f}) {
            glm::vec4 clip(0, 0, 0, 1);
            clip[axis] = side;
            if (sample(clip)) throw std::runtime_error("Dazzle marker admitted a clip-plane equality");
        }
    }
    if (sample({0, 0, -.8f, 1}))
        throw std::runtime_error("Biased marker survives in front of the near plane");
    if (sample({.999f, 0, 0, 1}) || sample({0, -.999f, 0, 1}))
        throw std::runtime_error("Dazzle marker read past the viewport");
}
} // namespace

int main() {
    try { lamp_textures(); registration(); angular_fade(); centre_marker(); }
    catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
