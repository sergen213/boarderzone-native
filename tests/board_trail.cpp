#include "board_trail.hpp"
#include "trajectory.hpp"
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;
void check(bool condition, const char* message) {
    if (!condition) throw std::logic_error(message);
}

const HeightField flat{32, 32, 1, std::vector<float>(32 * 32, 0)};
constexpr TrailSettings config{2, 1, 1, 1, .05f, .8f, 2, 4, 1};

void move(BoardTrail& trail, float z, float y = 0, BoardSlip slip = {1, 0}) {
    SnowCover cover;
    cover.snow_depth[0] = .5f;
    cover.snow_solidity[0] = .25f;
    trail.sample(flat, cover, {8, y, z}, glm::mat3(1), {.25f,.75f}, slip);
}

void cadence() {
    BoardTrail trail(config);
    check(trail.due() && !trail.due() && trail.due(), "Board trail did not sample alternating ticks");
    move(trail, 8);
    const auto first = trail.strip(0);
    check(first.size() == 2 && first[0].v == .02f && first[1].v == first[0].v, "Missing initial seam");
    move(trail, 8.25f);
    move(trail, 8.5f);
    check(trail.strip(0).size() == 2 && trail.strip(0).back().v == 1, "Partial steps accumulated");
    move(trail, 9);
    move(trail, 9.25f);
    check(trail.strip(0).size() == 3 && trail.strip(0).back().v == 2.5f, "Committed step lost or UV quantized");
    move(trail, 10);
    check(trail.strip_count() == 2 && trail.strip(0).back().v == 4 && trail.strip(1).front().v == .02f &&
          trail.strip(0).back().lanes[2].surface == trail.strip(1).front().lanes[2].surface, "Rollover lost its seam");
    move(trail, 11);
    move(trail, 12);
    check(trail.strip_count() == 2 && trail.strip(0).front().lanes[1].surface.z == 10,
          "Oldest completed strip not recycled");
    for (int i = 0; i < 500; ++i) move(trail, 12);
    check(trail.strip_count() == 2, "Stationary board aged out a completed strip");
    trail.reset();
    check(trail.strip_count() == 0 && trail.due(), "Backward seek retained marks or cadence");
}

void contacts() {
    BoardTrail trail(config);
    move(trail, 8, -.25f);
    const auto strip = trail.strip(0);
    const auto& row = strip.front().lanes;
    check(row[0].surface == glm::vec3(7.75f,0,8) && row[2].surface == glm::vec3(8.25f,0,8),
          "Straight travel must bring both trail edges to the board midpoint");
    check(row[1].alpha == .375f && row[1].light_normal == row[1].normal && row[0].light_normal != row[0].normal,
          "Coverage or side lighting ignored the snow depth");
    move(trail, 8.25f, .25f, {-.8,.6});
    check(trail.strip(0).back().lanes[0].surface.x == 8.25f && trail.strip(0).back().lanes[1].alpha == .375f,
          "Reverse skid or absolute gap");
    move(trail, 8.5f, 0, {0,1});
    check(trail.strip(0).back().lanes[0].surface == glm::vec3(7.75f,0,9.25f),
          "Broadside travel must retain the first corner");
    move(trail, 8.625f, 0, {.8,-.6});
    check(trail.strip(0).back().lanes[0].surface == glm::vec3(7.75f,0,7.875f),
          "Forward negative-side skid selected the wrong diagonal");
    move(trail, 8.75f, -1);
    move(trail, 9, -1.125f);
    check(trail.strip_count() == 1 && trail.strip(0).back().lanes[1].surface.z == 9 &&
          !trail.strip(0).back().lanes[1].alpha, "Out-of-reach point must finish with a transparent end");
    move(trail, 9.25f, -2);
    check(trail.strip_count() == 1, "Airborne strip started");
    move(trail, 10);
    check(trail.strip_count() == 2 && trail.strip(1).front().lanes[1].surface.z == 10, "Landing bridged a gap");
    move(trail, 12);
    check(trail.strip(1).front().lanes[1].surface.z == 10, "Exactly two lengths discarded the strip");
    move(trail, 14.25f);
    check(trail.strip_count() == 2 && trail.strip(1).front().lanes[1].surface.z == 14.25f &&
          trail.strip(0).back().lanes[1].surface.z == 9, "Teleport did not discard just the active strip");
}

void lifted_vertex() {
    // Rounding the product first cancels X to zero on this slope.
    const TrailLane lane{{.075f, 0, 2}, {-.75f, .6614378f, 0}, {0, 0, 1}, 1};
    const auto vertex = lane.position(.1f);
    check(vertex.x == 0x1p-29f && vertex.y == .6614378f * .1f && vertex.z == 2,
          "Trail lift rounded early or followed the shaded normal");
}

void break_at_capacity() {
    auto settings = config;
    settings.segments = 1;
    settings.length = 1;
    settings.retained = 0;
    BoardTrail trail(settings);
    move(trail, 8);
    move(trail, 9, settings.depth);
    check(trail.strip_count() == 1 && trail.strip(0).front().lanes[1].surface.z == 9,
          "Exact contact depth suppressed the new seam at zero lifetime");
    move(trail, 10, std::nextafter(settings.depth, 2.f));
    check(trail.strip_count() == 0,
          "Out-of-reach rollover started another strip or retained the finished one");
    move(trail, 10.5f);
    check(trail.strip_count() == 1 && trail.strip(0).front().lanes[1].surface.z == 10.5f,
          "Landing did not restart the sole strip at the new contact");
}

void rotated_board() {
    BoardTrail trail(config);
    SnowCover cover;
    cover.snow_depth[0] = .5f;
    // Board +Z points east and board +X points south. Reverse travel
    // with negative lateral slip starts at corner 2, not corner 0.
    const glm::mat3 axes({0,0,-1}, {0,1,0}, {1,0,0});
    const auto sample = [&](glm::vec3 velocity) {
        const auto slip = board_slip(flat, {8,-1,8}, velocity, axes[2]);
        trail.sample(flat, cover, {8,0,8}, axes, {.25f,.75f}, slip);
    };
    sample({-4,0,3});
    const auto& skid = trail.strip(0).front().lanes;
    check(skid[0].surface == glm::vec3(7.25f,0,7.75f) && skid[2].surface == glm::vec3(8.75f,0,8.25f),
          "Reverse skid ignored the rotated board diagonal");
    sample({0,0,0});
    const auto& stopped = trail.strip(0).back().lanes;
    check(stopped[0].surface == glm::vec3(8,0,8.25f) && stopped[2].surface == glm::vec3(8,0,7.75f),
          "Stationary slip retained the previous skid instead of the two edge midpoints");
}

void near_cutoff() {
    BoardTrail trail(config);
    move(trail, 8);
    SnowCover cover;
    cover.snow_depth[0] = .5f;
    // Distance is strictly over two steps even though it rounds to 2.
    trail.sample(flat, cover, {8 + 0x1p-12f, -.125f, 10}, glm::mat3(1), {.25f,.75f}, {1,0});
    const auto row = trail.strip(0).front();
    check(trail.strip_count() == 1 && row.lanes[1].surface.z == 10,
          "A short lateral displacement was lost at the strip cutoff");
    check(row.lanes[1].alpha == 0x1.59999ap-1f, "Trail opacity rounded before applying snow coverage");
}

void interruptions() {
    BoardTrail trail(config);
    check(trail.due(), "Initial sample");
    move(trail, 8);
    move(trail, 8.5f);
    check(trail.close_strip() && !trail.close_strip(), "A hidden rider closed the same strip twice");
    check(!trail.due() && trail.due(), "Visibility restart lost the sampling phase");
    move(trail, 9);
    check(trail.strip_count() == 2 && trail.strip(0).back().lanes[1].surface.z == 8.5f &&
          trail.strip(1).front().lanes[1].surface.z == 9, "New mark bridged the hidden area");
    trail.reposition();
    check(trail.due() && trail.strip_count() == 1 && trail.strip(0).front().lanes[1].surface.z == 9,
          "Recovery erased the newest mark, retained too many or failed to reset cadence");
    move(trail, 20);
    check(trail.strip_count() == 2 && trail.strip(1).front().lanes[1].surface.z == 20,
          "Recovery joined different parts of the course");
}

void explicit_contacts() {
    SnowCover cover;
    cover.snow_depth[0] = .5f;
    cover.snow_solidity[0] = .25f;
    BoardTrail hand(config), body(config);
    const auto touch = [&](BoardTrail& trail, float z, float y = 0) {
        trail.sample_contact(flat, cover, {8, y, z}, nullptr);
    };
    touch(hand, 8);
    touch(body, 8, .25f);
    touch(hand, 8.5f);
    check(hand.strip_count() == 1 && body.strip_count() == 1 && hand.strip(0).back().v == 1 &&
          body.strip(0).back().lanes[1].surface.z == 8 && body.strip(0).back().lanes[1].alpha == .75f,
          "Overlapping body contact inherited the hand strip or absolute board gap");
    touch(hand, 9);
    touch(hand, 10);
    check(hand.strip_count() == 2, "Hand contact did not roll over at capacity");
    const auto& end = hand.strip(0).back();
    const auto& seam = hand.strip(1).front();
    check(end.v == 4 && seam.v == .02f && end.lanes[0].surface == seam.lanes[0].surface &&
          end.lanes[0].light_normal == seam.lanes[0].light_normal && end.lanes[0].alpha == seam.lanes[0].alpha,
          "Hand strip lost light or geometry across its texture restart");

    touch(body, 8.5f, -2);
    check(body.strip_count() == 1 && body.strip(0).back().lanes[1].alpha == 0,
          "Body lift-off did not finish with an unmarked end");
    touch(hand, 13);
    check(hand.strip_count() == 2 && body.strip_count() == 1 && hand.strip(0).back().lanes[1].surface.z == 10 &&
          hand.strip(1).front().lanes[1].surface.z == 13 && body.strip(0).back().lanes[1].surface.z == 8.5f,
          "Hand teleport bridged the gap or recycled a completed mark");
    hand.reposition();
    touch(hand, 20);
    check(hand.strip_count() == 2 && hand.strip(0).front().lanes[1].surface.z == 13 &&
          hand.strip(1).front().lanes[1].surface.z == 20,
          "Recovery erased a completed hand strip or joined across the warp");
}

void material_selection() {
    const auto settings = parse_settings("trail", R"(
        snow_trail_material_file="old.txt";
        snow_trail_material_file="tracks.txt";
        Snow_Trail_Material_File="ignored.txt";
    )");
    check(board_trail_material_file(settings) == "tracks.txt", "Wrong board trail material list");
    const auto materials = parse_settings("tracks", R"(
        material { texture="first.tga"; }
        material { texture="earlier.tga"; texture="ridge.tga"; Texture="ignored.tga"; }
        Material { texture="wrong-case.tga"; }
    )");
    check(board_trail_texture(materials) == "ridge.tga",
          "Board trail did not use the last exact material block and texture assignment");
}

void configured_strip() {
    BoardTrail trail(TrailSettings::load(parse_settings("trail", R"(
        snow_trail_width=1; snow_trail_polycount=4; snow_trail_width=2;
        snow_trail_polycount=10; snow_trail_length=1; snow_trail_material_file="marks.txt";
    )")));
    move(trail, 8);
    move(trail, 9);
    const auto& row = trail.strip(0).back();
    check(row.lanes[0].surface.x == 7.5f && row.lanes[2].surface.x == 8.5f,
          "Board mark ignored the revised strip width");
    check(row.v == .5f, "Partial trail settings lost the original step or texture scale");
    move(trail, 9.5f, .375f);
    move(trail, 10);
    check(trail.strip_count() == 2, "The default contact depth failed to break the strip");
}

void limits() {
    const auto load = [](const char* sizes) {
        return TrailSettings::load(parse_settings("trail", std::string(
            "snow_trail_lenght=20; snow_trail_width=1.8; snow_trail_tile=30; snow_trail_depth=1;"
            "snow_trail_alpha=1; snow_trail_yoff=.05; snow_trail_impact=.8;") + sizes));
    };
    const auto settings = load("snow_trail_polycount=25; snow_trail_lifetime=5.75;");
    check(settings.retained == 5, "Lifetime not truncated to completed meshes");
    for (auto sizes : {"snow_trail_polycount=0; snow_trail_lifetime=5;",
                       "snow_trail_polycount=25.5; snow_trail_lifetime=1;",
                       "snow_trail_polycount=4096; snow_trail_lifetime=1024;"}) {
        try { load(sizes); } catch (const std::runtime_error&) { continue; }
        throw std::logic_error("Unsafe strip storage accepted");
    }
}
} // namespace

int main() try {
    cadence();
    contacts();
    lifted_vertex();
    break_at_capacity();
    rotated_board();
    near_cutoff();
    interruptions();
    explicit_contacts();
    material_selection();
    configured_strip();
    limits();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
