#include "snow_contact.hpp"
#include "shadow_geometry.hpp"
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace boarder;
void check(bool ok, const char* error) { if (!ok) throw std::logic_error(error); }
void shadow_geometry() {
    const glm::vec3 a(0), b(2, 0, 0), c(0, 0, 2);
    std::vector<glm::vec3> vertices;
    append_shadow_triangle(vertices, a, b, c);
    append_shadow_triangle(vertices, a, b, b * 2.f);
    append_shadow_triangle(vertices, a, b, {1, 1.94e31f, 0});
    append_shadow_triangle(vertices, a, {1, std::numeric_limits<float>::infinity(), 0}, c);
    append_shadow_triangle(vertices, {std::numeric_limits<float>::quiet_NaN(), 0, 0}, b, c);
    check(vertices == std::vector<glm::vec3>{a, b, c}, "Invalid geometry entered the shadow scene");
}

void snow_light() {
    const glm::vec3 up(0, -1, 0), warm(.5f, .25f, .125f), ambient(.25f), albedo(.75f);
    std::vector<SnowPatch> patches(3, SnowPatch{0, up, {}, {}, 1});
    const auto bounce = [&] { return snow_irradiance(patches, 3, 0, 0, 1); };
    auto& donor = patches.back();
    donor.light = warm;
    donor.reflect(glm::vec3(0), albedo);
    check(bounce() == glm::vec3(0), "Flat snow illuminated itself");
    donor.height = -1;
    check(bounce() == glm::vec3(0), "Back-facing snow contributed light");
    donor.normal = {-1, 0, 0};
    const auto lamp = bounce();
    check(lamp.r > 0 && lamp.r < warm.r && lamp.g * 2 == lamp.r && lamp.b * 2 == lamp.g,
          "Indirect light lost its lamp color or attenuation");
    donor.light = ambient;
    donor.reflect(ambient, albedo);
    const auto sky = bounce();
    check(sky.b > sky.g && sky.g > sky.r && sky.r > 0 && sky.b < lamp.r,
          "Tucked-away snow did not receive a soft, cool sky bounce");
    donor.light = ambient + warm;
    donor.reflect(ambient, albedo);
    const auto mixed = bounce();
    check(glm::length(mixed - sky - lamp) < 1e-7f, "Sky bounce changed the reflected lamp color");
    donor.reflect(ambient, albedo * .5f);
    check(bounce() == mixed * .5f, "Changing snow reflectance did not scale indirect light");
    patches[1].height = -.75f;
    patches[1].cover = 0;
    check(bounce() == glm::vec3(0), "A bare ridge leaked light through the terrain");
    patches[1].height = 0;
    patches[0].cover = 0;
    check(bounce() == glm::vec3(0), "Bare road acquired snow lighting");
    patches[0].cover = 1;
    donor.height = 1.94e31f;
    check(bounce() == glm::vec3(0), "Extreme terrain height contaminated indirect light");
}

void snow_materials() {
    SnowCover cover;
    cover.softness[0] = .25f;
    cover.softness[1] = .75f;
    cover.trail_width[1] = 1.7f;
    cover.spray[0] = {3, .75f};
    cover.spray[1] = {6, 0};
    cover.spray[2] = {9, 1};
    const auto unmapped = cover.spray_at(8, 2);
    check(unmapped.dust == 3 && unmapped.stream == .75f, "Unmapped ground ignored authored spray");
    check(cover.trail_depth(8, 2) == .4f && cover.trail_solidity(8, 2) == .1f,
          "Unmapped preview lost default trail depth or solidity");
    const auto base = cover.trail_at(8, 2);
    check(base.softness == .25f && base.width_scale == 1.f, "Missing material map changed base snow");
    cover.trail_width[0] = 7;
    check(cover.filtered_trail_width(8, 2) == 7 && cover.trail_at(8, 2).width_scale == 4,
          "Original and Persistent did not keep their distinct unmapped widths");
    cover.trail_width[0] = 1.f;

    // Constant tiles: mixed snow/powder, then each alone with an unused ID.
    // The middle row changes slots, introduces a third ID, and repeats one.
    // The last row tests a zero first weight and independent second weights.
    constexpr unsigned char tiles[]{
        3,0,0,0, 3,0,0,0,
        1,0,0,0, 85,170,0,1,
        1,0,0,0, 255,0,0,255,
        1,0,0,0, 0,255,255,1,
        1,0,0,0, 0,255,255,0,
        1,0,0,0, 255,0,2,1,
        1,0,0,0, 85,170,1,1,
        1,0,0,0, 0,255,2,0,
        1,0,0,0, 255,85,2,1,
        1,0,0,0, 85,170,1,1
    };
    auto directory = (fs::temp_directory_path() / "boarder-snow-XXXXXX").string();
    if (!mkdtemp(directory.data())) throw std::runtime_error("Cannot create snow fixture");
    struct Scratch {
        fs::path path;
        ~Scratch() { std::error_code ignored; fs::remove_all(path, ignored); }
    } scratch{directory};
    const auto file = scratch.path / "map.bin";
    std::ofstream(file, std::ios::binary).write(reinterpret_cast<const char*>(tiles), sizeof tiles);
    const MaterialMap map(file);
    cover.map = &map;
    cover.set_world_extent(float(map.columns()), float(map.rows()));
    const auto mixed = cover.trail_at(8, 2);
    check(mixed.softness == cover.at(8, 2) && std::abs(mixed.softness - 1.75f / 3) < 1e-6f &&
          std::abs(mixed.width_scale - 4.4f / 3) < 1e-6f, "Trail did not weight both material properties");
    const auto snow = cover.trail_at(24, 2), powder = cover.trail_at(40, 2);
    check(snow.softness == .25f && snow.width_scale == 1.f && powder.softness == .75f &&
          std::abs(powder.width_scale - 1.7f) < 1e-6f, "Zero-weight material altered trail");
    cover.snow_depth = {.5f, 2, 3};
    cover.snow_solidity = {.25f, .625f, .75f};
    // The two stored weights (85 and 170 times the float reciprocal of
    // 255) leave snow above a 1.5-unit gap. A float sum erases it.
    check(cover.trail_depth(8, 2) == 0x1.800000cp+0 &&
          std::abs(cover.trail_solidity(8, 2) - .5f) < 1e-6f,
          "Board trail did not sum raw material properties");
    check(std::abs(cover.trail_depth(15.25f, 15.25f) - 33.f / 32) < 1e-6f &&
          std::abs(cover.trail_solidity(15.25f, 15.25f) - .375f) < 1e-6f,
          "Board trail lost a corner slot change or renormalized missing material");
    check(cover.trail_depth(24, 2) == .5f && cover.trail_solidity(40, 2) == .625f &&
          std::abs(cover.trail_depth(15.25f, 40) - 1.125f) < 1e-6f,
          "Board trail used an unassigned ID or skipped the first ID's neighbor");
    check(std::abs(cover.trail_depth(31.25f, 24) - 2.25f) < 1e-6f &&
          std::abs(cover.trail_depth(24, 40) - 11.f / 3) < 1e-6f && cover.spray_at(24, 40).dust == 9,
          "Board trail did not gate the second ID by its origin weight");
    check(std::abs(cover.trail_depth(48, 48) - 4.f / 3) < 1e-6f,
          "Board trail missed the first matching weight for both IDs at the clamped edge");
    cover.trail_width = {2, 8, 31};
    check(std::abs(cover.filtered_trail_width(15.25f, 15.25f) - 33. / 8) < 1e-6 &&
          std::abs(cover.trail_at(15.25f, 15.25f).width_scale - 10.f / 3) < 1e-6f,
          "Generic trail used the clamped Persistent width or renormalized a missing material");
    // One quarter material 2 from the right, three quarters material 0 here.
    check(std::abs(cover.filtered_trail_width(15.25f, 40) - (31. * .25 + 2. * .75)) < 1e-6,
          "Generic trail excluded the first material when only neighboring tiles supplied it");
    const auto spray = cover.spray_at(8, 2);
    check(std::abs(spray.dust - 2.5f) < 1e-6f && std::abs(spray.stream - .125f) < 1e-6f &&
          cover.spray_at(24, 2).dust == 3 && cover.spray_at(40, 2).dust == 3 &&
          cover.spray_at(40, 2).stream == 0, "Spray did not separately average both active materials");
    check(std::abs(cover.spray_at(15.25f, 15.25f).dust - 63.f / 32) < 1e-6f,
          "Dust missed a corner slot change or included an unrelated material");
    check(std::abs(cover.spray_at(14.75f, 15).dust - 1.75f) < 1e-6f,
          "Dust used the same rounding for the sample origin and the fraction");
    check(cover.spray_at(30, 31.75f).dust == 9 && std::abs(cover.spray_at(48, 48).dust - 2) < 1e-6f,
          "Dust did not clamp corner indices or prefer the first matching slot");

    constexpr unsigned char boundary_tiles[]{
        2,0,0,0, 1,0,0,0,
        1,0,0,0, 255,0,0,1,
        1,0,0,0, 255,0,1,0
    };
    const auto boundary_file = scratch.path / "boundary.bin";
    std::ofstream(boundary_file, std::ios::binary)
        .write(reinterpret_cast<const char*>(boundary_tiles), sizeof boundary_tiles);
    const MaterialMap boundary_map(boundary_file);
    cover.map = &boundary_map;
    cover.set_world_extent(61.f, 16.f);
    // Exact cell 15 borders a different material at 16. The reciprocal
    // round-trip widens the pitch and puts the fraction just below one.
    const auto boundary = cover.spray_at(15.f * 61.f / 32.f, 0.f);
    check(boundary.dust == 3 && boundary.stream == .75f,
          "Reconstructed world width sampled the wrong side of the material boundary");
}

void live_deck_contact() {
    const HeightField grid{16, 16, 1, std::vector<float>(256, 10)};
    SnowCover cover;
    cover.softness[0] = .7f;
    const glm::vec2 size(.14f, .55f);
    const glm::vec3 deck(8.f, 9.9f, 8.f);
    const auto flat = deck_snow_contact(grid, cover, deck, glm::mat3(1), size);
    check(flat && glm::length(flat->point - deck) < 1e-5f && std::abs(flat->half_length - size.y) < 1e-5f,
          "Grounded deck lost its full, centered footprint");
    check(!deck_snow_contact(grid, cover, {8, 9, 8}, glm::mat3(1), size),
          "A deck over snow but out of reach produced a footprint");

    const glm::mat3 pitch{glm::vec3(1, 0, 0), glm::vec3(0, .8f, -.6f), glm::vec3(0, .6f, .8f)};
    const auto nose = deck_snow_contact(grid, cover, {8, 9.57f, 8}, pitch, size);
    check(nose && nose->point.z > 8.3f && nose->half_length < .2f,
          "A nose touchdown was centered under the floating deck or pressed its lifted tail");
    const glm::mat3 roll{glm::vec3(.6f, .8f, 0), glm::vec3(-.8f, .6f, 0), glm::vec3(0, 0, 1)};
    const auto heel = deck_snow_contact(grid, cover, {8, 9.75f, 8}, roll, size);
    check(heel && heel->point.x > 8.04f, "A low edge did not engage while the deck center was above the snow");

    cover.softness[0] = 0.f;
    check(!deck_snow_contact(grid, cover, deck, glm::mat3(1), size), "A hard surface retained a powder footprint");
}

void contacts() {
    const HeightField grid{16, 16, 1, std::vector<float>(256, 10)};
    const auto snow = SnowCover::response(.2f, 0, .1f);
    check(SnowCover::response(0, 0, 1) == 0 && SnowCover::response(1, .6f, 1) == 0,
          "Hard surfaces should not deform");
    check(snow > 0 && snow < SnowCover::response(1, .6f, 0) && snow > SnowCover::response(.2f, 0, .3f),
          "Snow cover should respond to depth and packing");
    Trajectory route;
    route.orientations.assign(20, glm::mat3(1));
    route.no_contact.resize(20);
    for (int i = 0; i < 20; ++i) route.points.push_back({8, 9.4f, float(i) / 4});
    for (int i = 0; i < 14; ++i) {
        route.no_contact[i] = 1;
        route.points[i].y = 8.f + float(i) / 16;
    }
    route.no_contact[14] = 1;
    check(landing_impact(grid, route, 14) == 0, "Near-snow no-contact sample generated a landing");
    route.no_contact[14] = 0;
    check(std::abs(landing_impact(grid, route, 14) - .85f) < 1e-5f && landing_impact(grid, route, 15) == 0,
          "Landing not isolated to a single threshold crossing");
    route.no_contact[10] = 0;
    check(landing_impact(grid, route, 14) == 0, "An interrupted gap generated a landing burst");
    const glm::vec3 along(0, 0, 1);
    check(!near_snow(grid, {-1, 9.5f, 1}, along) && !near_snow(grid, {8, 11, 1}, along),
          "Outside or buried point passed");
    const TrackPoint high{8, 9, 8}, previous{8, 8.8f, 7.9f}, falling{8, 7, 6};
    check(!near_snow(grid, high, along), "High flat board emitted snow");
    glm::mat3 pitch(1);
    pitch[1] = {0, .8f, -.6f};
    pitch[2] = {0, .6f, .8f};
    check(landing_impact(grid, high, previous, glm::mat3(1), &falling) == 0,
          "Unsupported board generated a landing");
    check(landing_impact(grid, high, high, pitch, &falling) == 0 &&
          landing_impact(grid, high, falling, pitch, &falling) == 0,
          "Stopped motion or a discontinuity generated a landing");
    check(landing_impact(grid, high, previous, pitch, &falling) == 1, "Landing on the nose missed the initial burst");
    pitch[1].z *= -1;
    pitch[2].y *= -1;
    check(landing_impact(grid, high, previous, pitch, &falling) == 1, "Landing on the tail missed the initial burst");
}
} // namespace
int main() {
    try { contacts(); live_deck_contact(); snow_materials(); shadow_geometry(); snow_light(); }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
