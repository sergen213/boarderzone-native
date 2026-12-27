#include "ride_objects.hpp"
#include "fence_layout.hpp"
#include "installation.hpp"
#include "model_axes.hpp"

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;
constexpr RideBasis identity{1, 0, 0, 0, 1, 0, 0, 0, 1};
constexpr RideBasis quarter_turn{0, -1, 0, 1, 0, 0, 0, 0, 1};

void check(bool condition, const char* reason) {
    if (!condition) throw std::logic_error(reason);
}

bool close(float actual, float expected) {
    return std::abs(actual - expected) < 1e-6f;
}

bool absent(const SceneryContact& hit) {
    return hit.depth == std::numeric_limits<float>::max();
}

RideTriangle plane(float y) {
    return {{{-2, y, -2}, {2, y, -2}, {0, y, 2}}};
}

void model_space() {
    // The first dot rounds to 2^24 before translation. A combined affine
    // transform instead leaves a one-unit gap between adjacent faces.
    surrender::Mesh mesh{};
    mesh.transform = {16777216, 0, .25f, -16777216, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    const ModelAxes axes(parse_settings("angles.txt", "object_default_x_angle = 1.5708;"));
    const auto point = axes.position(mesh, {1,32,4}, {1,1,1});
    check(point.x == 0, "mesh translation preceded rotation rounding");
    check(point.y == -4.000115871429443f && point.z == 31.999984741210938f,
          "authored angle was replaced by an exact quarter turn");
    const ModelAxes aligned(parse_settings("angles.txt", "object_default_x_angle = 0;"));
    check(aligned.position(mesh, {1,32,4}, {1,2,3}) == glm::vec3(0,64,12),
          "object scale or authored basis ignored");
}

void model_placement() {
    HeightField grid{4, 4, 1, std::vector<float>(16)};
    for (unsigned row = 0; row < grid.rows; ++row) grid.heights[row * grid.columns + 3] = 12;
    const glm::mat3 turn{{0, 0, -1}, {0, 1, 0}, {1, 0, 0}};
    const ModelPlacement tree(grid, turn, {2, 0, 2}, {}, 2, 2);
    // At world X=0 the two negative spline taps select the far column:
    // (1/6 + 2/3) * 12 = 10. The strip starts at world Y=-4.
    const auto point = tree.world({0, -1, -1});
    check(point.x == 0 && close(point.y, 3) && point.z == 2,
          "Fit must sample the rotated strip in world coordinates");
    check(tree.fitted({0, .5f, -1}) == glm::vec3(0, 5.25f, -1),
          "Below-base offset must be restored before undoing the placement scale");

    const ModelPlacement clipped(grid, turn, {2, 0, 2}, {}, 2, -2);
    check(clipped.world({0, 3, -1}) == glm::vec3(0, 4, 2) &&
          clipped.world({0, 1, -1}) == glm::vec3(0, 2, 2),
          "Negative melt clips only points beyond the strip, without a ground blend");

    // In the inverse X row the equal and opposite large terms cancel
    // before the small tilt contribution. Summing Z first loses it.
    constexpr float diagonal = .70710678f, tilt = 0x1p-30f;
    const glm::mat3 tilted{{diagonal, diagonal, tilt}, {-diagonal, diagonal, 0},
                           {-diagonal * tilt, -diagonal * tilt, 1}};
    const ModelPlacement crown(grid, tilted, {}, {}, 1, .5f);
    check(crown.fitted({0, -1, tilt}).x == tilt * tilt,
          "Even vertices above the strip must take the batch inverse transform");
}

void radial_depth() {
    RideBody body{};
    body.rotation = identity;
    const std::array faces{plane(.25f), plane(-.25f), plane(-.5f)};
    const std::array objects{RideObject{{}, 3, {}, identity, 1, faces}};
    const auto hits = ride_object_contacts(body, {.5f, .75f, .25f}, objects);
    check(close(hits[0].depth, .25f), "odd count selects the nearest plane");
    check(hits[0].normal == glm::vec3(0, -16, 0), "raw cross product, not a unit normal");
    const float tip = std::sqrt(.75f * .75f + .42f * .42f) * (2.f / 3);
    check(close(hits[1].depth, tip), "tip casts through the body origin, not vertically");
    check(absent(hits[3]), "upper probe is not a scenery ray");
}

void crossing_parity() {
    RideBody body{};
    body.rotation = identity;
    const std::array faces{RideTriangle{{{-1, .25f, -1}, {1, .25f, -1}, {1, .25f, 1}}},
                           RideTriangle{{{-1, .25f, -1}, {1, .25f, 1}, {-1, .25f, 1}}}};
    const std::array objects{RideObject{{}, 2, {}, identity, 1, faces}};
    const auto hits = ride_object_contacts(body, {.5f, .5f, .5f}, objects);
    check(absent(hits[0]), "both faces count at the shared edge");
    check(!absent(hits[1]) && !absent(hits[2]), "each tip intersects one triangle");
    check(hits[1].normal == glm::vec3(0, -4, 0), "tip face winding");
}

void endpoint_depth() {
    RideBody body{};
    body.rotation = identity;
    const RideTriangle face = plane(.5f);
    const std::array objects{RideObject{{}, 3, {}, identity, 1, {&face, 1}}};
    const auto hits = ride_object_contacts(body, {.5f, 1, .25f}, objects);
    check(hits[0].depth == 0, "a segment starting on the face counts");
    check(close(hits[1].depth, .25f * (1 + .42f * .42f)), "zero centre distance leaves tip distance squared");
    check(absent(hits[2]), "plane behind the cast origin");
}

void block_activation() {
    RideBody body{};
    body.rotation = identity;
    RideTriangle face{{{.001f, .25f, 0}, {1, .25f, 0}, {1, .25f, 1}}};
    const std::array objects{RideObject{{}, 2, {}, identity, 1, {&face, 1}}};
    // The center ray lies on the extension of AB. Its first edge cross
    // vanishes, so only the padded block test can reject the false hit.
    const auto center = [&] { return ride_object_contacts(body, {.5f, .5f, .5f}, objects)[0]; };
    check(absent(center()), "a ray tangent to the padded block must stay inactive");
    face[0].x = .0005f;
    check(close(center().depth, .25f), "the block padding must admit the collinear ray");

    auto trial = body;
    trial.position.y = 1;
    const RideHull hull{};
    const auto sweep = [&] { return sweep_ride_objects(body, hull, trial, hull, {0,1,0}, objects); };
    check(sweep().has_value(), "a sweep inside the block padding must reach the face");
    face[0].x = .001f;
    check(!sweep(), "a tangent sweep must not activate the object");

    const std::array faces{face, plane(-.125f)};
    const std::array blocks{RideFaceBlock({&faces[0], 1}), RideFaceBlock({&faces[1], 1})};
    std::array grouped{RideObject{{}, 2, {}, identity, 1, faces}};
    grouped.front().blocks = blocks;
    const auto hit = ride_object_contacts(body, {.5f, .5f, .5f}, grouped);
    check(close(hit[0].depth, .625f), "a second block must not expand the first block's bounds");
}

void separation_projection() {
    const HeightField flat{8, 8, 1, std::vector<float>(64, 1)};
    RideBody body{};
    body.rotation = identity;
    RideHull hull{};
    glm::vec3 previous{};
    std::array faces{plane(.25f), RideTriangle{{{.125f,0,1}, {.125f,0,2}, {.125f,1,1}}}};
    const std::array objects{RideObject{{}, 3, {}, identity, 1, faces}};
    // G 10002210: projection onto the vertical face lies beyond A but
    // exactly on line AB. Its plane wins over the horizontal crossing.
    check(separate_ride_objects(body, previous, hull, objects, flat) &&
          body.position.x < -.95f && body.position.y == 0 && previous == body.position,
          "first-edge extension must direct separation along the vertical face normal");

    const std::array blocks{RideFaceBlock({faces.data(), 1}), RideFaceBlock({&faces[1], 1})};
    auto indexed = objects;
    indexed.front().blocks = {blocks.data(), 1};
    body.position = previous = {};
    check(separate_ride_objects(body, previous, hull, indexed, flat) &&
          body.position.y < -4 && body.position.x == 0,
          "A face outside the collision blocks must not redirect separation");
    indexed.front().blocks = blocks;
    body.position = previous = {};
    check(separate_ride_objects(body, previous, hull, indexed, flat) &&
          body.position.x < -.95f && body.position.y == 0,
          "A block missed by the rays must still participate in the nearest-face search");

    // Same triangle, same winding. With BC first, the projection is
    // rejected and the closest vertex is farther than the horizontal face.
    faces[1] = {faces[1][1], faces[1][2], faces[1][0]};
    body.position = previous = {};
    check(separate_ride_objects(body, previous, hull, objects, flat) &&
          body.position.y < -4 && body.position.x == 0 && previous == body.position,
          "outside projection must fall back to finite edges and vertices");
}

void nearly_opposing_normals() {
    const HeightField flat{8, 8, 1, std::vector<float>(64, 1)};
    const auto front = plane(0);
    const RideTriangle back{front[1], front[0], front[2]};
    const auto separate = [&](float tilt) {
        const float x = 0x1p-13f + tilt, z = 0x1p-13f - tilt;
        const RideBasis left{1,-x,0, x,1,z, 0,-z,1}, right{1,x,0, -x,1,-z, 0,z,1};
        const glm::vec3 origin{0, .25f, 0};
        const std::array objects{RideObject{origin, 3, origin, left, 1, {&front, 1}},
                                 RideObject{origin, 3, origin, right, 1, {&back, 1}}};
        RideBody body{};
        body.rotation = identity;
        glm::vec3 previous{};
        check(separate_ride_objects(body, previous, {}, objects, flat) && previous == body.position,
              "Both faces must overlap the hull and shift its previous position");
        return body.position;
    };
    // The Y components cancel. Both squared sums round to float epsilon,
    // but the second retains a positive excess in X² before the comparison.
    const auto equal = separate(0);
    check(equal.x > .5f && equal.z == 0, "Exactly epsilon must separate along the fallback X axis");
    const auto above = separate(0x1p-26f);
    check(above.x > .5f && above.z > .5f, "A barely longer sum must preserve the diagonal escape direction");
}

void sweep_sound() {
    RideBody previous{};
    previous.rotation = identity;
    auto trial = previous;
    trial.position.y = 1;
    const RideHull hull{};
    const RideTriangle near = plane(.25f), far = plane(.75f);
    std::array objects{RideObject{{}, 3, {}, identity, 1, {&far, 1}, {.file = "rock.au", .source = 4}},
                       RideObject{{}, 3, {}, identity, 1, {&near, 1}, {.file = "plank.au", .source = 1}}};
    const auto sweep = [&] {
        return sweep_ride_objects(previous, hull, trial, hull, {0, 1, 0}, objects);
    };
    const auto hit = sweep();
    check(hit && hit->collision_sound.file == "plank.au" && hit->collision_sound.source == 1,
          "closer mesh replaces both sample and source");
    std::swap(objects[0], objects[1]);
    const auto reordered = sweep();
    check(reordered && reordered->collision_sound.file == "plank.au" && reordered->collision_sound.source == 1,
          "later mesh must not steal the collision sound");
    objects[1].triangles = {&near, 1};
    objects[0].collision_sound = {};
    const auto silent = sweep();
    check(silent && silent->collision_sound.file.empty(), "silent mesh wins ties without borrowing another sample");
    check(!sweep_ride_objects(previous, hull, trial, hull, {0, -1, 0}, objects),
          "receding mesh cannot trigger a sound");
}

void fence_models() {
    const auto first = parse_settings("fence", R"(idx=12; material_file="a"; trimesh_file="b";)");
    const auto missing = parse_settings("fence", R"(idx=12; material_file="a"; trimesh_file="Not_Defined";)");
    const auto other = parse_settings("fence", R"(material_file="a"; trimesh_file="c";)");
    FenceCatalog catalog;
    catalog.add(first);
    catalog.add(missing);
    catalog.add(other);
    check(!catalog.resolve(99), "Missing mesh cannot load another model for fallback");
    check(catalog.resolve(12) == 12 && &catalog.model(12) == &first && catalog.resolve(99) == 12,
          "A placeholder overwrote the real model or an unloaded mesh was substituted");
    check(catalog.resolve(0) == 0 && catalog.resolve(99) == 0, "Fallback must use the lowest loaded mesh index");
}

void fence_placement() {
    const HeightField flat{32, 32, 1, std::vector<float>(32 * 32)};
    const auto placement = parse_settings("fence", R"(
        control_points={{0,0,0},{6,0,0},{12,0,0},{18,0,0}};
        trimesh_idx_list=" 257 ; 258 ";
        location_offset={1,2,3};
    )");
    FenceLayout layout(placement, flat);
    std::uint32_t random = 1;
    const glm::vec3 local{2, 4, 1};
    check(layout.index() == 1 && layout.place({2, 2, .25f, true}, random) && layout.index() == 2,
          "A spacer must advance the mesh sequence and use the low byte of each ID");
    check(layout.transform(local) == local, "Collapsed visual span must leave even the space model untouched");
    const glm::vec3 visual[]{{0, 0, 0}, {1, 1, 1}};
    check(layout.place(fence_panel({}, visual), random), "A valid mesh failed after a zero-width spacer");
    const auto begin = layout.transform(visual[0]), end = layout.transform(visual[1]);
    check(begin.x >= 8 && begin.x < 8.031f && begin.y == 2 && begin.z == 3 &&
          end.x - begin.x >= 4 && end.x - begin.x < 4.031f && end.y == 3 && std::abs(end.z - 4) < .001f,
          "Default width must scale both the gap and the next panel, before applying the offset");
}

void fence_groups() {
    const SceneryBounds visual{{-40, 0, 0}, {40, 0, 0}};
    FenceGroupBounds group;
    group.append(visual, {}, 256);
    check(!group.full(), "Visual extent or an exact count of 256 split a fence");
    group.append(visual, {}, 1);
    check(group.full(), "Visual-only panels must count towards the group triangle limit");

    group = {};
    group.append(visual, {{0, 0, 0}, {20, 0, 0}}, 1);
    check(!group.full(), "A collision radius of exactly ten must not split the group");
    group.append(visual, {{20, 0, 0}, {21, 0, 0}}, 1);
    check(group.full() && group.bounds.center() == glm::vec3(0),
          "Split on accumulated space vertices but retain visual bounds for the origin");
}

void live_bounds() {
    RideObject object{{}, 4, {3, 5, 7}, quarter_turn, 2, {}};
    const std::array vertices{glm::vec3(1, 1, 1), glm::vec3(2, 0, 2), glm::vec3(1.5f, .5f, 1.5f)};
    object.index_live_mesh(vertices);
    // The first two vertices extend all three maxima, so only the last
    // vertex contributes to the minimum.
    check(object.spatial_bounds->low == glm::vec3(1.8f, 7.8f, 9.8f) &&
          object.spatial_bounds->high == glm::vec3(3.2f, 9.2f, 11.2f),
          "live box must apply scale, rotation and translation before upper-first reduction and padding");
    object.index_live_mesh({});
    check(object.spatial_bounds->low == object.origin && object.spatial_bounds->high == object.origin,
          "an empty live mesh collapses to its origin without padding");
}

void spatial_priority() {
    RideBody body{};
    body.rotation = identity;
    RideTriangle left{{{0, .25f, -2}, {0, .25f, 2}, {-2, .25f, 0}}};
    RideTriangle right{{{0, .25f, -2}, {0, .25f, 2}, {2, .25f, 0}}};
    const auto side = [&](float direction, const RideTriangle& face, std::size_t source) {
        RideObject object{body.position, 3, body.position, identity, 1, {&face, 1}, {.file = {}, .source = source}};
        auto& box = object.spatial_bounds.emplace();
        box.include(body.position + glm::vec3(0, .25f, -2));
        box.include(body.position + glm::vec3(direction, .25f, 2));
        return object;
    };
    body.position = {0, 0, 8};
    std::array objects{side(2, right, 1), side(-2, left, 2)};
    const auto center = [&] { return ride_object_contacts(body, {.5f, .5f, .5f}, objects)[0]; };
    check(center().normal.y == -8, "across the root split the lower half is popped first");
    body.position.x = 16;
    objects = {side(-2, left, 2), side(2, right, 1)};
    check(center().normal.y == 8, "adjacent leaf members are visited immediately in ascending octant order");

    std::swap(right[0], right[1]);
    auto start = body, end = body;
    start.position.y = -8192;
    end.position.y = 8192;
    std::swap(objects[0], objects[1]);
    const auto sweep = sweep_ride_objects(start, {}, end, {}, {0, 1, 0}, objects);
    check(sweep && sweep->collision_sound.source == 2, "a covered subtree visits even leaf siblings in reverse");

    // More than the original cache reserve, all in the same leaf. A
    // distinct last member must not be dropped or merged by placement.
    std::vector<RideObject> many(60, objects[0]);
    const auto nearer = plane(.375f);
    many.back().triangles = {&nearer, 1};
    check(close(ride_object_contacts(body, {.5f, .5f, .5f}, many)[0].depth, .125f),
          "all strict sphere matches remain eligible beyond the reserved count");
}

void spatial_deduplication() {
    const HeightField flat{8, 8, 1, std::vector<float>(64, 1)};
    const RideTriangle both{{{-1, .25f, -2}, {1, .25f, -2}, {0, .25f, 2}}};
    const RideTriangle right{{{0, .25f, -2}, {0, .25f, 2}, {2, .25f, 0}}};
    std::array objects{RideObject{{}, 3, {}, identity, 1, {&both, 1}},
                       RideObject{{}, 3, {}, identity, 1, {&right, 1}}};
    objects[0].spatial_bounds = SceneryBounds{{-1, .25f, -2}, {1, .25f, 2}};
    objects[1].spatial_bounds = SceneryBounds{{0, .25f, -2}, {2, .25f, 2}};
    RideBody body{};
    body.rotation = identity;
    glm::vec3 previous{};
    check(separate_ride_objects(body, previous, {}, objects, flat) &&
          body.position.x > .5f && body.position.y == 0 && previous == body.position,
          "one four-leaf and one two-leaf obstacle must cancel once each, selecting the fallback X axis");
}

void transforms_and_selection() {
    RideBody body{};
    body.position = {3, 5, 7};
    body.rotation = quarter_turn;
    const RideTriangle near = plane(.25f), far = plane(.125f);
    std::array objects{RideObject{body.position, 6, {3.25f, 5, 7}, quarter_turn, 2, {&far, 1}},
                       RideObject{body.position, 6, {3.25f, 5, 7}, quarter_turn, 2, {&near, 1}}};
    check(objects[0].world_point({1, 2, 3}) == glm::vec3(-.75f, 7, 13),
          "Collision preview must scale and rotate about the origin, not the bounds center");
    const auto hits = ride_object_contacts(body, {.5f, .5f, .5f}, objects);
    check(close(hits[0].depth, .125f), "minimum per object remains in mesh units");
    check(hits[0].normal == glm::vec3(16, 0, 0), "object normal rotated back to world space");
    auto reverse = near;
    std::swap(reverse[0], reverse[1]);
    objects[0].triangles = {&reverse, 1};
    const auto tie = ride_object_contacts(body, {.5f, .5f, .5f}, objects);
    check(tie[0].normal == glm::vec3(-16, 0, 0), "equal depths preserve the first object's normal");
}
} // namespace

int main() try {
    model_space();
    model_placement();
    radial_depth();
    crossing_parity();
    endpoint_depth();
    block_activation();
    separation_projection();
    nearly_opposing_normals();
    sweep_sound();
    fence_models();
    fence_placement();
    fence_groups();
    live_bounds();
    spatial_priority();
    spatial_deduplication();
    transforms_and_selection();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
