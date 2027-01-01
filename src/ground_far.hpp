#pragma once

#include "ground_bands.hpp"

#include <array>
#include <cstdint>
#include <vector>

namespace boarder {
class LightOcclusion;

// The far band of a widened view. A stride-eight cell is one quad per paint
// pass and does not depend on the camera, so the course's cells are built and
// uploaded once, ordered in square tiles. A frame draws index ranges for the
// tiles wholly inside the band and copies only the cells along its edge, when
// that set changes. The result depends on this frame's band alone.
class GroundFar {
public:
    void prepare(hr::render::IRenderer& renderer, const GroundSurface& surface, const GroundBand& band,
                 glm::vec3 eye, const glm::mat4& clip_from_world, LightOcclusion& occlusion);
    // Calls draw(mesh, first index, index count) for one material pass of this frame.
    template <class Draw> void for_each_range(unsigned pass, Draw&& draw) const {
        for (const auto [first, count] : tile_ranges_[pass]) draw(tiles_, first, count);
        if (const auto [first, count] = edge_ranges_[pass]; count) draw(edge_, first, count);
    }
    unsigned rows() const { return unsigned(spans_.size()); }

private:
    static constexpr unsigned tile_cells = 8; // 64 world units square.

    struct Range { std::uint32_t first, count; };
    // Cells [left, right) of one cell row.
    struct CellSpan {
        unsigned row, left, right;
        bool operator==(const CellSpan&) const = default;
    };
    struct Sphere {
        glm::vec3 center{};
        float radius = 0;
    };
    struct EdgeBlocker {
        Range range;
        Sphere bounds;
    };

    void build(hr::render::IRenderer& renderer, const GroundSurface& surface);
    void select_tiles(LightOcclusion& occlusion);
    void rebuild_edge(hr::render::IRenderer& renderer);
    // Position of a cell in tile-major order, the order of the static indices.
    std::size_t ordinal(unsigned row, unsigned column) const;

    hr::render::MeshHandle tiles_ = 0, edge_ = 0;
    std::vector<hr::render::Vertex> vertices_, edge_vertices_;
    std::vector<std::uint32_t> indices_, edge_indices_;
    // Per pass, the first static index of each cell by ordinal, and an end entry.
    std::array<std::vector<std::uint32_t>, 32> starts_;
    std::vector<Sphere> tile_bounds_;
    unsigned columns_ = 0, cell_rows_ = 0;

    std::vector<CellSpan> spans_, edge_cells_, previous_edge_cells_;
    std::array<std::vector<Range>, 32> tile_ranges_;
    std::array<Range, 32> edge_ranges_{};
    std::vector<EdgeBlocker> edge_blockers_;
};
} // namespace boarder
