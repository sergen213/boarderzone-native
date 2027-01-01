#pragma once

#include "surrender/hx.hpp"
#include <glm/vec3.hpp>
#include <span>
#include <vector>

namespace boarder {
// Dense indices in first-corner order, before sharing shade across UV and
// material seams. Every slot, even on a discarded face, has a valid index.
std::vector<std::uint32_t> mesh_render_indices(const surrender::Mesh& mesh);

struct MeshCorners {
    static constexpr std::uint32_t discarded = 0xfffffffeu;
    std::vector<std::uint32_t> indices;
    std::vector<glm::vec3> normals;
};

// Material slots are resolved before matching. Preserve the original face order
// with a discarded marker for removed faces. Only live meshes need shade normals.
MeshCorners mesh_corners(const surrender::Mesh& mesh, std::span<const std::uint32_t> material_slots,
                         std::span<const glm::vec3> positions = {});

// Enhanced lighting. Gives every point the index of one representative point
// within `weld_tolerance` of it on each axis; a representative gives its own.
inline constexpr float weld_tolerance = 1e-3f;
std::vector<std::uint32_t> weld_positions(std::span<const glm::vec3> points);

// Edges stay hard above this dihedral angle: rocks, barrels, five-sided poles
// and the folded snow caps of the walls fold less; boxes, house walls and board
// sides fold more.
inline constexpr float crease_degrees = 75.f;
// Two disjoint HX smoothing groups mark an authored edge, but the models also
// carry them across nearly flat faces, where they only show as a seam. Faces
// without a group say nothing: whole walls were exported that way.
inline constexpr float authored_crease_degrees = 30.f;

// Smooth surface normals of a triangle list, three corners per face, one
// result per corner. Corners at one place share a normal across faces joined by
// smooth edges, weighted by their corner angles, whatever their texture or
// material. `masks` holds one HX smoothing mask per face, zero for none.
// Degenerate faces give zero.
std::vector<glm::vec3> smooth_corner_normals(std::span<const glm::vec3> corners,
                                             std::span<const std::uint32_t> masks);

// Baked and terrain-fitted batches accumulate by render index, not shade.
glm::vec3 batch_face_vector(glm::vec3 a, glm::vec3 b, glm::vec3 c);
glm::vec3 mesh_unit_normal(glm::vec3 sum);
} // namespace boarder
