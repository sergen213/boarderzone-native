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

// Baked and terrain-fitted batches accumulate by render index, not shade.
glm::vec3 batch_face_vector(glm::vec3 a, glm::vec3 b, glm::vec3 c);
glm::vec3 mesh_unit_normal(glm::vec3 sum);
} // namespace boarder
