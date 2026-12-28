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
    if (textures.glow.name != "testdata/flake.tga" || !textures.centre.name.empty() ||
        textures.glow.extent != std::array{0, 0} || !textures.glow.mipmaps ||
        texture_precision(textures.glow.format, false) != TexturePrecision::rgb565)
        throw std::runtime_error("Missing lamp textures did not share the mipmapped packed glow at its source extent");
    const auto separate = dazzle_textures(parse_settings("light", R"(
        dazzle_texture_name = "glow.tga";
        dazzle_texture_format = "4444";
        dazzle_texture_width = 64;
        dazzle_texture_use_mipmap = 0;
        dazzle_centre_texture_name = "bulb.tga";
        dazzle_centre_texture_height = 32;
    )"));
    if (separate.glow.name != "glow.tga" || separate.centre.name != "bulb.tga" ||
        separate.glow.extent != std::array{64, 0} || separate.centre.extent != std::array{0, 32} ||
        separate.glow.mipmaps || !separate.centre.mipmaps ||
        texture_precision(separate.glow.format, false) != TexturePrecision::rgba4444 ||
        texture_precision(separate.centre.format, false) != TexturePrecision::rgb565)
        throw std::runtime_error("Centre texture inherited a glow request override");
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

void dense_registration() {
    constexpr SceneryBounds west{{0, 0, 0}, {16, 2, 2}};
    constexpr SceneryBounds both{{0, 0, 0}, {32, 2, 2}};
    const std::array carriers{
        LampCarrier{{{1, 1, 1}, {1.5f, 2, 2}}, 0, 65},
        LampCarrier{{{17, 1, 1}, {17.5f, 2, 2}}, 65, 1},
    };
    std::array<CourseLamp, 66> lamps{};
    for (auto& lamp : lamps) lamp.halo.glow.scale = {1, 1};
    lamps[0].halo.glow.scale.x = -1;
    lamps[1].halo.glow.scale.y = 0;
    lamps[65].halo.position.z = 20; // Behind the eye, but first in activation order.
    std::array<std::size_t, 64> crowded{65, 0};
    for (std::size_t i = 2; i < crowded.size(); ++i) crowded[i] = i;
    std::array<std::size_t, 64> quiet{0};
    for (std::size_t i = 1; i < quiet.size(); ++i) quiet[i] = i + 1;

    DazzleSelection selection;
    selection.load(64, carriers.size());
    if (!std::ranges::equal(selection.select(both, carriers, lamps), crowded) ||
        !std::ranges::equal(selection.select(west, carriers, lamps), quiet) ||
        !std::ranges::equal(selection.select(both, carriers, lamps), crowded))
        throw std::runtime_error("Dazzle cap did not follow activation order after moving out and seeking back");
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
    render::SceneParams view;
    view.projection[2][2] = -1;
    LightOcclusion depth;
    depth.enabled = true;
    DazzleProbes probes;
    const auto sample = [&](glm::vec4 clip) {
        probes.begin(view, {20, 30, 101, 51}, depth);
        probes.append(clip, .3f);
        return probes.visible(0);
    };
    const auto blocked_at = [&](float distance) {
        depth.begin({}, {0, 0, -1}, .01f);
        const auto center = glm::vec3(2.f / 101, -2.f / 51, -.35f) * (distance / .35f);
        constexpr float half_width = .001f;
        std::array<render::Vertex, 3> panel;
        panel[0].position = center + glm::vec3(-half_width, -half_width, 0);
        panel[1].position = center + glm::vec3(half_width, -half_width, 0);
        panel[2].position = center + glm::vec3(0, half_width, 0);
        constexpr std::array indices{0u, 1u, 2u};
        depth.submit_terrain(panel, indices, center, .002f);
        return !sample({0, 0, 1, 2});
    };
    if (!blocked_at(.349f) || blocked_at(.351f))
        throw std::runtime_error("Dazzle depth bias or odd viewport sample is misplaced");
    depth.begin({}, {0, 0, -1}, .01f);
    for (int axis = 0; axis < 3; ++axis) {
        for (float side : {-1.f, 1.f}) {
            glm::vec4 clip(0, 0, .7f, 1);
            clip[axis] = side;
            // If equality is admitted, the following clear marker lands in
            // row 1's packed slot even when the first pixel is out of bounds.
            probes.begin(view, {20, 30, 101, 51}, depth);
            probes.append(clip, .3f);
            probes.append({0, 0, .7f, 1}, .3f);
            if (probes.visible(0) || probes.visible(1))
                throw std::runtime_error("Dazzle marker admitted a clip-plane equality");
        }
    }
    if (sample({0, 0, -.8f, 1}))
        throw std::runtime_error("Biased marker survives in front of the near plane");
    if (sample({.999f, 0, .7f, 1}) || sample({0, -.999f, .7f, 1}))
        throw std::runtime_error("Dazzle marker read past the viewport");
}

void packed_markers() {
    render::SceneParams view;
    view.projection[2][2] = -1;
    LightOcclusion depth;
    depth.begin({}, {0, 0, -1}, .01f);
    DazzleProbes probes;
    const glm::vec4 rejected{1, 0, .7f, 1}, clear{0, 0, .7f, 1};
    for (const auto unsampleable : {glm::vec4{.999f, 0, .7f, 1}, glm::vec4{0, 0, -.8f, 1}}) {
        probes.begin(view, {20, 30, 101, 51}, depth);
        probes.append(rejected, .3f);
        probes.append(clear, .3f);
        probes.append(unsampleable, .3f);
        probes.append(clear, .3f);
        // The rejected source cannot read slot zero. Row 1 reads the missed
        // marker in slot 1; row 2 reads the later clear marker; no slot 3 was written.
        if (probes.visible(0) || probes.visible(1) || !probes.visible(2) || probes.visible(3))
            throw std::runtime_error("Visibility lost the distinction between source rows and packed slots");
    }
    probes.begin(view, {20, 30, 101, 51}, depth);
    probes.append(rejected, .3f);
    probes.append(clear, .3f);
    probes.append(clear, .3f);
    if (!probes.visible(1) || probes.visible(2))
        throw std::runtime_error("An unwritten packed slot retained the previous frame's visibility");
}
} // namespace

int main() {
    try { lamp_textures(); registration(); dense_registration(); angular_fade(); centre_marker(); packed_markers(); }
    catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
