#include "shadow_projection.hpp"
#include "installation.hpp"
#include "ride_objects.hpp"

#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>

namespace {
using namespace boarder;
using Board = std::array<glm::vec3, 4>;
constexpr float sunlight = std::numeric_limits<float>::max();
const HeightField flat{16, 16, 2, std::vector<float>(16 * 16, 0.f)};

void check(bool ok, const char* reason) {
    if (!ok) throw std::logic_error(reason);
}

void position(glm::vec3 actual, glm::vec3 expected) {
    check(std::abs(actual.x - expected.x) < .0001f && std::abs(actual.y - expected.y) < .0001f &&
          std::abs(actual.z - expected.z) < .0001f, "Wrong projected world corner");
}

void marker_links() {
    const ShadowMarker markers[]{
        {"arm", "hand", 2}, {"hand", "", 1}, {"back", "back", 3},
        {"leg", "foot", 4}, {"hand", "hand", .5f}, {"", "", 0},
    };
    const auto links = resolve_shadow_links(markers);
    check(links.size() == 2, "Missing, empty or self-only attachments created a shadow strip");
    check(links[0].from == 0 && links[0].to == 4 && links[0].from_radius == 2 && links[0].to_radius == .5f,
          "A duplicate marker did not use the last matching point and its radius");
    check(links[1].from == 4 && links[1].to == 1 && links[1].to_radius == 1,
          "A marker linking to its own name should select the last other point");
}

void distance_bands() {
    const float limits[]{25, 100, 625};
    check(shadow_distance_band({3, 4, 0}, {}, limits) == 0, "Exact shadow distance dropped the near model");
    check(shadow_distance_band({5, 0, 0}, {-2e-7f, 0, 0}, limits) == 1,
          "Rounding the coordinate difference hid a shadow distance change");
    check(shadow_distance_band({5, 0, 0}, {-5e-8f, 0, 0}, limits) == 0,
          "Compared an unrounded squared distance instead of the stored value");
    check(shadow_distance_band({0, 0, 26}, {}, limits) == 3, "Far shadow lost the last observer band");
}

void board_offsets() {
    const BoardFrame frame{{1024, 5, 2048}, {1,0,0, 0,1,0, 0,0,1}};
    const auto deck = board_shadow_offsets(frame, {.1f, .2f}, {1024, 4, 2048});
    constexpr float x = .0999755859375f, z = .199951171875f;
    check(deck == Board{{{-x, 1, z}, {x, 1, z}, {x, 1, -z}, {-x, 1, -z}}},
          "Board shadow lost the stored world-corner precision or perimeter order");
    const BoardFrame turned{{0, 1, 0}, {0,0,1, 0,1,0, -1,0,0}};
    const auto rotated = board_shadow_offsets(turned, {2, 3}, {0, 1, 0});
    check(rotated[0] == glm::vec3(3, 0, 2) && rotated[2] == glm::vec3(-3, 0, -2),
          "Board offsets did not follow the physical side and forward axes");
}

void strips() {
    const glm::vec3 origin(16, 1, 16);
    const ShadowLight sun{{16, -999, 16}, {0, -1, 0}, {.2f, .4f, .8f}, sunlight, 0};
    const glm::vec3 points[]{{0, 0, 0}, {0, 4, 0}, {2, 2, 0}, {3e-7f, 0, 0}};
    const ShadowLink links[]{{0, 1, 1, 1}, {0, 3, 1, 1}, {0, 2, 1, .5f}, {2, 2, 1, 1}};
    const Board board{{{-2, 0, 3}, {2, 0, 3}, {2, 0, -3}, {-2, 0, -3}}};
    ShadowCorner corners[8];
    check(project_shadow(flat, sun, origin, points, links, board, corners) == 8,
          "Parallel and collapsed links must leave no gaps");
    const glm::vec3 expected[]{{15, -.15f, 17}, {15, -.15f, 15}, {18.5f, -.15f, 15.5f}, {18.5f, -.15f, 16.5f},
                               {14, -.15f, 19}, {18, -.15f, 19}, {18, -.15f, 13}, {14, -.15f, 13}};
    for (unsigned i = 0; i < 8; ++i) {
        position(corners[i].position, expected[i]);
        check(corners[i].color == 0xffcc6633u, "Sunlight channel order or alpha");
    }
}

ShadowCorner corner(const HeightField& terrain, glm::vec3 origin, const ShadowLight& light) {
    ShadowCorner result[4];
    const Board board{{{0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}}};
    check(project_shadow(terrain, light, origin, {}, {}, board, result) == 4, "Missing board without links");
    return result[0];
}

void terrain() {
    // At spacing two the third trial (three world units) overshoots by
    // .025 world units, already within .02 cells. Do not halve it again.
    const glm::vec3 origin(16, -2.375f, 16);
    const glm::vec3 toward(.6f, -.8f, 0);
    const ShadowLight sun{origin + 1000.f * toward, toward, {1, 1, 1}, sunlight, 0};
    position(corner(flat, origin, sun).position, {14.2f, -.15f, 16});
    const ShadowLight horizontal{{1016, -1, 16}, {1, 0, 0}, {1, 1, 1}, sunlight, 0};
    position(corner(flat, {16, -1, 16}, horizontal).position, {-24, -.15f, 16});

    auto slope = flat;
    for (unsigned i = 0; i < slope.heights.size(); ++i)
        slope.heights[i] = (float(i % slope.columns) + 1) * slope.spacing - 16;
    // The spline evaluates to x - 16. A buried caster snaps vertically;
    // the unit normal is (1,-1,0)/sqrt(2), not straight up.
    const ShadowLight side{{-982, 4, 16}, {-1, 0, 0}, {1, 0, 0}, sunlight, 0};
    const auto hit = corner(slope, {18, 4, 16}, side);
    position(hit.position, {18, 1.85f, 16});
    check(hit.color == 0xff00004cu, "Signed sun cosine must wrap -180 to byte 76");

    // A vertical ray stays at X=6.36. Reconstructing world coordinates
    // mid-search moves it one cell-coordinate ULP up this steep slope.
    slope.spacing = 3;
    for (unsigned i = 0; i < slope.heights.size(); ++i)
        slope.heights[i] = (float(i % slope.columns) - 1) * 30;
    const ShadowLight vertical{{6.36f, -1000, 9}, {0, -1, 0}, {1, 1, 1}, sunlight, 0};
    const auto steep = corner(slope, {6.36f, 0, 9}, vertical).position;
    check(steep.x == 6.36f && steep.y == 3.4500036239624023f && steep.z == 9,
          "Shadow probe left grid space before reaching the receiver");
}

void stream_receivers() {
    // A horizontal ray never crosses flat ground. The last two budget
    // units still buy a full four-unit step, away from the light.
    position(stream_shadow_receiver(flat, {16, -1, 16}, {0, 0, -1}), {16, 0, 68});
    position(stream_shadow_receiver(flat, {16, 1, 16}, {1, 0, 0}), {16, 0, 16});

    auto slope = flat;
    for (unsigned i = 0; i < slope.heights.size(); ++i)
        slope.heights[i] = (float(i % slope.columns) + 1) * slope.spacing - 16;
    // On y = x - 16, the first trial at x=16 penetrates by .0075
    // or .0125 cells. Only the first is within the stream tolerance.
    position(stream_shadow_receiver(slope, {20, .015f, 16}, {1, 0, 0}), {16, 0, 16});
    // Trial 13 rolls back to the previous X but keeps the height at 16.
    position(stream_shadow_receiver(slope, {20, .025f, 16}, {1, 0, 0}), {16.0625f, 0, 16});
}

void lamps() {
    const glm::vec3 origin(16, 1, 16);
    ShadowLight lamp{{16, -2, 16}, {0, -1, 0}, {.8f, .4f, 3}, 2, 4};
    const auto color = [&] { return corner(flat, origin, lamp).color; };
    check(color() == 0xffff3366u, "Lamp attenuation, saturation or inclusive range before lift");
    lamp.range_squared = 3.99f;
    check(color() == 0, "Out-of-range lamp must be transparent");
    lamp.range_squared = 4;
    lamp.position.y = .5f;
    check(color() == 0, "Back-facing lamp must be transparent");
    lamp.position.y = 0;
    check(color() == 0, "Coincident lamp must be transparent");
    lamp.position.y = -.01f;
    lamp.intensity = .0005f;
    check(color() == 0xffff3366u, "Near lamp must floor squared distance only after normalization");
}
} // namespace

int main() try {
    marker_links();
    distance_bands();
    board_offsets();
    strips();
    terrain();
    stream_receivers();
    lamps();
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
