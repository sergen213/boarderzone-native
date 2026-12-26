#pragma once

#include "surrender/hx.hpp"
#include <glm/vec3.hpp>
#include <span>
#include <vector>

namespace boarder {
// Dense indices in first-corner order, before sharing shade across UV and
// material seams. Every slot, even on a discarded face, has a valid index.
std::vector<std::uint32_t> mesh_render_indices(const surrender::Mesh& mesh);
// Match corners in the raw HX mesh, but measure face normals after transforming
// its positions. Discarded faces and zero sums retain three-component zeros.
std::vector<glm::vec3> mesh_normals(const surrender::Mesh& mesh, std::span<const glm::vec3> positions);
} // namespace boarder
