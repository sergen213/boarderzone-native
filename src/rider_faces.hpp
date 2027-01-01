#pragma once

#include "mesh_normals.hpp"

#include <glm/glm.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <span>
#include <vector>

namespace boarder {
struct RiderFaces {
    std::vector<std::uint32_t> indices;
    std::vector<std::uint32_t> source_vertex;
    std::vector<glm::dvec3> normals;
    // Enhanced lighting, fixed from the bind pose so that posing costs the same.
    // Both empty: area weights, one normal per HX position.
    std::vector<double> weights; // Per authored face corner: its angle over the face's doubled area.
    std::vector<std::array<std::uint32_t, 2>> joins; // A position shaded together with another: it, the other.

    // Call with the unmirrored bind pose, before posing.
    void smooth(std::span<const glm::dvec3> bind) {
        weights.assign(indices.size(), 0);
        joins.clear();
        for (std::size_t i = 0; i < indices.size(); i += 3) {
            const std::array p{bind[source_vertex[indices[i]]], bind[source_vertex[indices[i + 1]]],
                               bind[source_vertex[indices[i + 2]]]};
            const double area = glm::length(glm::cross(p[1] - p[0], p[2] - p[0]));
            if (!(area > 0)) continue;
            for (unsigned j = 0; j < 3; ++j)
                weights[i + j] = std::atan2(area, glm::dot(p[(j + 1) % 3] - p[j], p[(j + 2) % 3] - p[j])) / area;
        }
        update(bind, false);
        // Separate HX positions at one place shade as one unless the surfaces fold sharply.
        const std::vector<glm::vec3> points(bind.begin(), bind.end());
        const auto weld = weld_positions(points);
        const double crease = std::cos(glm::radians(double(crease_degrees)));
        for (std::uint32_t v = 0; v < weld.size(); ++v)
            if (weld[v] != v && glm::dot(normals[v], normals[weld[v]]) >= crease) joins.push_back({v, weld[v]});
    }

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
            if (weights.empty()) {
                normals[a] += n;
                normals[b] += n;
                normals[c] += n;
            } else {
                normals[a] += n * weights[i];
                normals[b] += n * weights[i + 1];
                normals[c] += n * weights[i + 2];
            }
        }
        for (const auto [vertex, other] : joins) normals[other] += normals[vertex];
        for (auto& n : normals) {
            const auto length = glm::length(n);
            if (length > 0) n /= length;
        }
        for (const auto [vertex, other] : joins) normals[vertex] = normals[other];
    }

private:
    bool reversed_ = false;
};
} // namespace boarder
