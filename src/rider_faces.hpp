#pragma once

#include <glm/glm.hpp>
#include <algorithm>
#include <cstdint>
#include <span>
#include <vector>

namespace boarder {
struct RiderFaces {
    std::vector<std::uint32_t> indices;
    std::vector<std::uint32_t> source_vertex;
    std::vector<glm::dvec3> normals;

    void update(std::span<const glm::dvec3> positions, bool reflected) {
        // HMG_3DE 1001a652–1001a662 calls srMeshModel::flipFaces only on a
        // stance change. Swap whole corners so UVs stay with their vertices.
        if (reflected != reversed_) {
            for (std::size_t i = 0; i < indices.size(); i += 3) std::swap(indices[i], indices[i+1]);
            reversed_ = reflected;
        }

        // The model matrix reflects both positions and normals at draw time.
        // Accumulate in authored winding, sharing area weights across UV seams.
        const unsigned first = reflected ? 1 : 0;
        const unsigned second = 1 - first;
        std::ranges::fill(normals, glm::dvec3(0));
        for (std::size_t i = 0; i < indices.size(); i += 3) {
            const auto a = source_vertex[indices[i+first]];
            const auto b = source_vertex[indices[i+second]];
            const auto c = source_vertex[indices[i+2]];
            const auto n = glm::cross(positions[b] - positions[a], positions[c] - positions[a]);
            normals[a] += n;
            normals[b] += n;
            normals[c] += n;
        }
        for (auto& n : normals) {
            const auto length = glm::length(n);
            if (length > 0) n /= length;
        }
    }

private:
    bool reversed_ = false;
};
} // namespace boarder
