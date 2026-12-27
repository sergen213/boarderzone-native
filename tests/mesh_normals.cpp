#include "mesh_normals.hpp"

#include <glm/geometric.hpp>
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
    try { seams(); masks(); proximity(); degenerate(); resolved_materials(); face_precision(); split_fan(); }
    catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
