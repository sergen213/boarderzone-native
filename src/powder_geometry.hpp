#pragma once

#include "render/renderer.h"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace boarder {
struct GroundIndexRange {
    std::uint32_t first = 0, count = 0;
    bool operator==(const GroundIndexRange&) const = default;
};

using GroundDrawRanges = std::array<GroundIndexRange, 32>;

struct PowderPatch {
    glm::vec4 bounds{}; // XZ lower/upper bounds, snapped to original ground cells
    unsigned divisions = 0;
    bool operator==(const PowderPatch&) const = default;
};

PowderPatch powder_patch(unsigned ground_level, float stride, glm::vec4 dirty, glm::vec4 window);

struct PowderGeometry {
    std::vector<hr::render::Vertex> vertices;
    std::vector<std::uint32_t> indices;
    GroundDrawRanges ranges;

    float displacement_weight(glm::vec2 xz) const;
    bool displaces(unsigned pass) const { return displaced_passes_ & (1u << pass); }

    // Refine painted snow and its coincident layers in draw order. The
    // original mesh remains the source for clearance and occlusion.
    bool refine(std::span<const hr::render::Vertex> source_vertices, std::span<const std::uint32_t> source_indices,
                const GroundDrawRanges& source_ranges, const PowderPatch& patch, unsigned powder_materials);

private:
    // Index the uploaded triangles by source footprint without copying the mesh.
    struct Footprint {
        glm::vec4 bounds;
        float prefix_right;
        std::uint32_t index_first, strip_first, strip_end;
    };
    struct Strip {
        glm::vec4 bounds;
        std::uint32_t index_end;
    };
    std::vector<Footprint> faces_;
    std::vector<Strip> strips_;
    unsigned displaced_passes_ = 0;
};
} // namespace boarder
