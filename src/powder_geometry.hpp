#pragma once

#include "render/renderer.h"

#include <array>
#include <cstdint>
#include <span>
#include <unordered_map>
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

    // Index the uploaded triangles by source footprint without copying the mesh.
    struct Footprint {
        glm::vec4 bounds;
        float prefix_right;
        std::uint32_t index_first, strip_first, strip_end;
        std::uint32_t subdivision; // Names the face's triangles and rows; new when they change.
    };
    struct Strip {
        glm::vec4 bounds;
        std::uint32_t index_end;
    };

    float displacement_weight(glm::vec2 xz) const;
    bool displaces(unsigned pass) const { return displaced_passes_ & (1u << pass); }
    // What displacement_weight searches, for kernels that repeat it. The
    // revision changes with every refine().
    std::span<const Footprint> faces() const { return faces_; }
    std::span<const Strip> strips() const { return strips_; }
    std::uint64_t revision() const { return revision_; }

    // Refine painted snow and its coincident layers in draw order. The
    // original mesh remains the source for clearance and occlusion.
    bool refine(std::span<const hr::render::Vertex> source_vertices, std::span<const std::uint32_t> source_indices,
                const GroundDrawRanges& source_ranges, const PowderPatch& patch, unsigned powder_materials);

private:
    // What one source triangle's subdivision follows from; all 32-bit words.
    struct FaceKey {
        std::array<hr::render::Vertex, 3> corners;
        std::array<float, 3> coverage, altitude;
        std::array<std::uint32_t, 3> pinned;
        std::uint32_t divisions;
    };
    // Its new vertices, its triangles (indices 0..2 are the corners, further
    // ones count into vertices) and the triangles' lattice rows.
    struct Subdivision {
        FaceKey key;
        std::vector<hr::render::Vertex> vertices;
        std::vector<std::uint32_t> indices;
        std::vector<Strip> strips;
        std::uint64_t used = 0;
        std::uint32_t serial = 0;
    };
    const Subdivision& subdivision(const FaceKey& key);

    // The camera changes the drawn rows every frame but hardly any face of
    // the patch: keep the faces of the last refine().
    std::unordered_map<std::uint64_t, Subdivision> cache_;
    std::uint64_t refined_ = 0;
    std::uint32_t serials_ = 0;
    std::vector<Footprint> faces_;
    std::vector<Strip> strips_;
    std::uint64_t revision_ = 0;
    unsigned displaced_passes_ = 0;
};
} // namespace boarder
