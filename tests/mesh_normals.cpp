#include "mesh_normals.hpp"
#include "rider_faces.hpp"

#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;
const glm::vec3 x(1, 0, 0), y(0, 1, 0), z(0, 0, 1);

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void expect(glm::vec3 actual, glm::vec3 direction, const char* message) {
    check(glm::length(actual - glm::normalize(direction)) < 1e-5f, message);
}

surrender::Mesh fan() {
    surrender::Mesh mesh{};
    mesh.positions = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {0, 0, 0}};
    mesh.triangles = {{0, 1, 2}, {4, 2, 3}, {0, 3, 1}};
    return mesh;
}

std::vector<glm::vec3> normals(const surrender::Mesh& mesh) {
    std::vector<glm::vec3> positions;
    for (const auto& p : mesh.positions) positions.emplace_back(p[0], p[1], p[2]);
    return mesh_corners(mesh, mesh.material_ids, positions).normals;
}

void seams() {
    auto mesh = fan();
    auto indices = mesh_render_indices(mesh);
    check(indices[0] == indices[3] && indices[0] == indices[6], "equal positions with different HX indices");
    mesh.texture_coordinates.resize(3);
    mesh.texture_coordinates[1][0] = 1;
    mesh.material_ids = {7, 7, 8};
    indices = mesh_render_indices(mesh);
    check(indices[0] != indices[3] && indices[0] != indices[6] && indices[2] == indices[4],
          "UV and material split only the affected render vertices");
    const glm::vec3 transformed[] = {{0, 0, 0}, {2, 0, 0}, y, z, {0, 0, 0}};
    const auto n = mesh_corners(mesh, mesh.material_ids, transformed).normals;
    check(n.size() == 9 && n[0] == n[3] && n[3] == n[6], "missing masks smooth across seams");
    expect(n[0], x + 2.f * (y + z), "area weighting after nonuniform scale");
    expect(n[1], y + z, "wrong corner ordering at X");
    expect(n[2], x + 2.f * z, "wrong corner ordering at Y");
    expect(n[5], x + 2.f * y, "wrong corner ordering at Z");
}

void masks() {
    auto mesh = fan();
    mesh.smoothing_masks = {0, 0, 0};
    const auto flat = normals(mesh);
    const auto indices = mesh_render_indices(mesh);
    for (unsigned i = 0; i < 3; ++i) {
        check(flat[i] == z && flat[i + 3] == x && flat[i + 6] == y, "flat face winding");
        check(indices[i] == i && indices[i + 3] == i + 3 && indices[i + 6] == i + 6, "zero masks welded");
    }
    mesh.smoothing_masks = {1, 0x80000000u, 0x80000001u};
    auto n = normals(mesh);
    expect(n[3], x + y, "newest compatible exact vertex wins");
    const auto tied = mesh_render_indices(mesh);
    check(tied[0] != tied[3] && tied[3] == tied[6] && n[0] == z, "mask bridge merged both groups");
    mesh.material_ids = {4, 4, 5};
    n = normals(mesh);
    expect(n[0], z + y, "material split must take the oldest compatible shade");
    check(n[3] == x, "last shade match was not retained");

    mesh.material_ids.clear();
    mesh.smoothing_masks = {1, 3, 2};
    n = normals(mesh);
    check(n[6] == y, "reusing an exact vertex cannot extend its mask");
    mesh.texture_coordinates.resize(3);
    mesh.texture_coordinates[1][1] = 0.5f;
    n = normals(mesh);
    expect(n[6], x + y + z, "a UV split keeps its own mask after inheriting a shade");
}

void proximity() {
    surrender::Mesh mesh{};
    mesh.positions = {{.5f, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {.500001f, 0, 0}, {10000, 0, 0}};
    mesh.triangles = {{0, 1, 2}, {4, 2, 3}};
    const auto indices = mesh_render_indices(mesh);
    check(indices[0] != indices[3], "nearby positions are not exact render vertices");
    const glm::vec3 transformed[] = {{0, 0, 0}, x, y, z, {.01f, 0, 0}, {10000, 0, 0}};
    const auto n = mesh_corners(mesh, mesh.material_ids, transformed).normals;
    check(n[0] == n[3] && n[0].x > .6f, "shade matching must precede transforms");
    // Radius 1, hash 6172.7998. X crosses into 6173 within tolerance;
    // Y stays in 6172 but exceeds the component threshold.
    mesh.positions[4] = {.50004f, 0, 0};
    check(normals(mesh)[0] == z, "near positions in different buckets welded");
    mesh.positions[4] = {.5f, .00011f, 0};
    check(normals(mesh)[0] == z, "bucket collision outside the weld tolerance");
}

void degenerate() {
    auto mesh = fan();
    mesh.triangles = {{0, 1, 4}, {0, 1, 2}};
    const auto n = normals(mesh);
    check(n.size() == 6 && n[0] == glm::vec3(0) && n[1] == glm::vec3(0) && n[3] == z,
          "repeated-position face must not inherit adjacent normals");
    mesh.triangles.push_back({0, 2, 1});
    for (const auto& sum : normals(mesh)) check(sum == glm::vec3(0), "cancelling faces produced an invalid normal");
}

void resolved_materials() {
    auto mesh = fan();
    mesh.material_ids = {7, 9, 9};
    mesh.smoothing_masks = {1, 3, 2};
    const std::uint32_t aliases[] = {4, 4, 4};
    const glm::vec3 points[] = {{0, 0, 0}, x, y, z, {0, 0, 0}};
    const auto live = mesh_corners(mesh, aliases, points);
    check(live.indices[0] == live.indices[3] && live.indices[0] != live.indices[6],
          "two IDs for one material must reuse the existing vertex without extending its mask");
    expect(live.normals[0], x + z, "material alias introduced a bridge between smoothing groups");
    check(live.normals[6] == y, "material alias lost the separate hard edge");

    mesh.triangles[0] = {0, 1, 4};
    const auto baked = mesh_corners(mesh, aliases);
    check(baked.indices[0] == MeshCorners::discarded && baked.indices[2] == MeshCorners::discarded &&
          baked.indices[3] == 0 && baked.indices[6] == 0,
          "removed faces consumed batch indices or affected vertex matching");
    const auto banner = mesh_render_indices(mesh);
    check(banner[0] == 0 && banner[2] == 2 && banner[3] == 3, "discarding scenery changed morph frame indexing");
}

void face_precision() {
    constexpr float large = 16777216.f;
    const glm::vec3 a(-1, 0, 0), b(large, large, 0), c(large, large, 1);
    surrender::Mesh mesh{};
    mesh.positions = {{-1, 0, 0}, {large, large, 0}, {large, large, 1}};
    mesh.triangles = {{0, 1, 2}};
    expect(normals(mesh)[0], x - y + z, "live face must spill only the second edge X");
    check(batch_face_vector(a, b, c) == glm::vec3(large, -large, 0), "batch face used live polygon spills");
    const auto area = batch_face_vector(a, b, {.5f * large, .5f * large, 1});
    check(area.z == -.5f * large, "batch edge rounded before the cross product");
    expect(mesh_unit_normal({1e30f, -1e30f, 0}), x - y, "normal length overflowed at float precision");
}

// A unit box, twelve faces wound outward, every corner its own vertex as at UV seams.
std::vector<glm::vec3> box() {
    std::vector<glm::vec3> corners;
    const auto quad = [&](glm::vec3 origin, glm::vec3 u, glm::vec3 v) {
        for (const auto p : {origin, origin + u, origin + u + v, origin, origin + u + v, origin + v})
            corners.push_back(p);
    };
    quad({0, 0, 0}, y, x); quad({0, 0, 1}, x, y);
    quad({0, 0, 0}, x, z); quad({0, 1, 0}, z, x);
    quad({0, 0, 0}, z, y); quad({1, 0, 0}, y, z);
    return corners;
}

void welding() {
    const glm::vec3 points[] = {{0, 0, 0}, {.0009f, 0, 0}, {.01f, 0, 0}, {-.0004f, .0004f, 0}};
    const auto weld = weld_positions(points);
    check(weld[0] == 0 && weld[1] == 0 && weld[2] == 2 && weld[3] == 0, "positions across cell borders not welded");
}

void creases() {
    const auto cube = box();
    const std::vector<std::uint32_t> masks(12, 1);
    const auto n = smooth_corner_normals(cube, masks);
    for (std::size_t c = 0; c < cube.size(); ++c) {
        const auto face = c - c % 3;
        expect(n[c], glm::cross(cube[face + 1] - cube[face], cube[face + 2] - cube[face]), "box edge rounded");
    }

    // Two faces folding by 45 degrees along a shared edge of the X axis,
    // the second written with separate copies of that edge.
    const std::vector<glm::vec3> fold{{0, 0, 0}, x, y, x, {0, 0, 0}, {0, -1, -1}};
    const std::vector<std::uint32_t> same{1, 1}, disjoint{1, 2}, none{0, 0}, half{1, 0};
    const auto soft = smooth_corner_normals(fold, same);
    check(soft[0] == soft[4] && soft[1] == soft[3], "gentle fold kept a seam");
    expect(soft[0], z + glm::normalize(z - y), "corner angles must weight the shared normal");
    const auto split = smooth_corner_normals(fold, disjoint);
    expect(split[0], z, "authored hard edge smoothed");
    expect(split[4], z - y, "authored hard edge smoothed");
    check(smooth_corner_normals(fold, none) == soft && smooth_corner_normals(fold, half) == soft,
          "a face without a smoothing group is not an authored edge");
    // Below the authored threshold disjoint masks are a seam, not a fold.
    const std::vector<glm::vec3> nearly{{0, 0, 0}, x, y, x, {0, 0, 0}, {0, -1, -.2f}};
    const auto healed = smooth_corner_normals(nearly, disjoint);
    check(healed[0] == healed[4], "nearly flat mask boundary stayed a seam");

    // Both sides of a two-sided sheet must not cancel each other.
    const std::vector<glm::vec3> sheet{{0, 0, 0}, x, y, {0, 0, 0}, y, x};
    const auto sides = smooth_corner_normals(sheet, same);
    expect(sides[0], z, "back face cancelled the front");
    expect(sides[3], -z, "front face cancelled the back");
}

// Two triangles hinged on the X axis, folding down by `degrees`, the hinge
// written twice as at a UV or material seam.
std::vector<glm::vec3> hinge(float degrees) {
    const float angle = glm::radians(degrees);
    return {{0, 0, 0}, x, y, x, {0, 0, 0}, {0, -std::cos(angle), -std::sin(angle)}};
}

void threshold() {
    const std::vector<std::uint32_t> same{1, 1}, disjoint{1, 2};
    const auto below = smooth_corner_normals(hinge(crease_degrees - 1), same);
    check(below[0] == below[4] && below[1] == below[3], "fold below the crease angle stayed hard");
    const auto above = smooth_corner_normals(hinge(crease_degrees + 1), same);
    expect(above[0], z, "fold above the crease angle was rounded");
    check(above[4] != above[0], "fold above the crease angle was rounded");
    const auto authored = smooth_corner_normals(hinge(authored_crease_degrees + 1), disjoint);
    expect(authored[0], z, "authored edge above its threshold was rounded");

    // A UV seam whose two copies differ by rounding only.
    auto seam = hinge(20);
    seam[3].y += .0004f;
    seam[4].z -= .0004f;
    const auto n = smooth_corner_normals(seam, same);
    check(n[0] == n[4] && n[1] == n[3], "seam copies within the weld tolerance stayed apart");
}

void mirrored() {
    // Half a ridge and its mirror image across the plane x = 0.
    std::vector<glm::vec3> corners{{0, 0, 0}, {1, 0, -.4f}, {0, 1, 0}};
    const std::vector<std::uint32_t> masks{1, 1};
    const auto flip = [](glm::vec3 p) { return glm::vec3(-p.x, p.y, p.z); };
    // Mirroring turns the winding over; an exporter swaps two corners back.
    for (const auto p : {flip(corners[0]), flip(corners[2]), flip(corners[1])}) corners.push_back(p);
    const auto joined = smooth_corner_normals(corners, masks);
    check(joined[0] == joined[3] && joined[2] == joined[4], "mirrored halves kept a seam");
    expect(joined[0], z, "shared normal left the mirror plane");
    check(glm::length(joined[1] - flip(joined[5])) < 1e-6f, "mirrored parts shade unalike");

    // Left inside out it must not cancel its neighbour to darkness.
    std::swap(corners[4], corners[5]);
    const auto inverted = smooth_corner_normals(corners, masks);
    for (const auto& n : inverted) check(std::abs(glm::length(n) - 1) < 1e-5f, "inside-out mirror cancelled normals");
    check(inverted[0].z > .9f && inverted[3].z < -.9f, "inside-out mirror shaded across the seam");

    // A rider changing stance is drawn mirrored by its matrix. The turned
    // winding must not move a normal or its corner weights.
    RiderFaces rider;
    rider.indices = {0, 1, 2, 0, 3, 1};
    rider.source_vertex = {0, 1, 2, 3};
    rider.normals.resize(4);
    const std::vector<glm::dvec3> bind{{0, 0, 0}, {1, 0, 0}, {0, 2, 0}, {0, -1, -1}};
    rider.smooth(bind);
    rider.update(bind, false);
    const auto upright = rider.normals;
    rider.update(bind, true);
    check(rider.indices[0] == 1 && rider.indices[1] == 0, "mirrored stance kept the face winding");
    check(rider.normals == upright, "mirrored rider pose changed its shading");
}

void collapsed_faces() {
    auto corners = hinge(20);
    const std::vector<std::uint32_t> pair{1, 1};
    const auto alone = smooth_corner_normals(corners, pair);
    // A repeated position and three points in a line, both on the hinge.
    for (const auto p : {glm::vec3(0), glm::vec3(0), x, glm::vec3(0), x, x * 2.f}) corners.push_back(p);
    const std::vector<std::uint32_t> masks{1, 1, 1, 1};
    const auto n = smooth_corner_normals(corners, masks);
    for (std::size_t c = 0; c < 6; ++c) check(n[c] == alone[c], "degenerate face bent its neighbours");
    for (std::size_t c = 6; c < n.size(); ++c) check(n[c] == glm::vec3(0), "degenerate face has a normal");
}

// Off must leave the rider's area-weighted sums exactly as they were.
void unsmoothed_rider() {
    RiderFaces rider;
    rider.indices = {0, 1, 2, 0, 3, 1, 4, 2, 3};
    rider.source_vertex = {0, 1, 2, 3, 0}; // Vertex 4 is a UV copy of position 0.
    rider.normals.resize(4);
    const std::vector<glm::dvec3> points{{.1, .2, .3}, {1.7, .1, -.2}, {.3, 2.9, .4}, {-.2, -1.1, -1.3}};
    rider.update(points, false);
    std::vector<glm::dvec3> expected(4, glm::dvec3(0));
    for (std::size_t i = 0; i < rider.indices.size(); i += 3) {
        const auto a = rider.source_vertex[rider.indices[i]], b = rider.source_vertex[rider.indices[i + 1]],
                   c = rider.source_vertex[rider.indices[i + 2]];
        const auto n = glm::cross(points[b] - points[a], points[c] - points[a]);
        expected[a] += n;
        expected[b] += n;
        expected[c] += n;
    }
    for (std::size_t i = 0; i < expected.size(); ++i)
        check(rider.normals[i] == expected[i] / glm::length(expected[i]), "smoothing off changed rider normals");
}

void split_fan() {
    auto mesh = fan();
    mesh.triangles.resize(4096);
    mesh.texture_coordinates.resize(mesh.triangles.size());
    for (unsigned i = 0; i < mesh.triangles.size(); ++i) {
        mesh.triangles[i] = mesh.triangles[i % 2];
        mesh.texture_coordinates[i][0] = static_cast<float>(i);
    }
    const auto n = normals(mesh);
    expect(n[0], x + z, "large fan failed to share across UV splits");
    check(n[0] == n[n.size() - 3], "late split lost the first shade");
}
} // namespace

int main() {
    try {
        seams(); masks(); proximity(); degenerate(); resolved_materials(); face_precision(); split_fan();
        welding(); creases(); threshold(); mirrored(); collapsed_faces(); unsmoothed_rider();
    }
    catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
