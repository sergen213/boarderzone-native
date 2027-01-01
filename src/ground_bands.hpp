#pragma once

#include "ground_spans.hpp"
#include "render/renderer.h"
#include "surface.hpp"

#include <array>
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace boarder {

struct GroundPoint {
    float height;
    glm::vec3 normal;
    std::uint32_t color;
    MaterialBlend paint;
};

// Stored in native lattice coordinates. Columns/rows count intervals; the
// outermost sample is present for the right and bottom sides of a cell.
struct GroundLattice {
    unsigned columns = 0, rows = 0;
    std::vector<GroundPoint> points;
    std::vector<MaterialBlend> seam_paint; // Next coarser mip, sampled at this lattice's coordinates.
    const GroundPoint& at(unsigned x, unsigned z) const {
        return points[std::size_t(z) * (columns + 1) + x];
    }
};

struct GroundPaletteEntry {
    glm::vec2 scale{}, offset{};
    hr::render::TextureHandle texture = 0;
    bool void_surface = false;
    float powder = 0; // Positive only for layers using the replacement snow material.
    bool snow = false; // Authored soft paint, independent of the replacement material.
};

struct GroundSurface {
    std::array<GroundLattice, 3> levels;
    std::array<GroundPaletteEntry, 16> palette;
    // Stride-four lights at odd two-unit Z rows. Even rows already exist in levels[1].
    std::vector<std::uint32_t> seam_colors;
    float step = 2; // world units per level-zero interval
    // Under smooth normals: the level-zero light and normals, a texel per
    // sample, which every band reads per pixel. Zero keeps vertex light.
    hr::render::TextureHandle light_map = 0, normal_map = 0;
    std::size_t map_bytes = 0;
};

// A clipped slab, in lattice indices at band.level. Raw rows remain available
// for original neighbor exposure tests and texture phase, even after clipping.
struct GroundSlab {
    const GroundSurface& surface;
    const GroundBand& band;
    unsigned row, left, right, top, bottom;
    glm::vec3 eye;
    const glm::mat4& clip_from_world;
    float stride() const { return surface.step * float(1u << band.level); }
    const GroundLattice& grid() const { return surface.levels[band.level]; }
    glm::vec3 position(unsigned x, unsigned z) const {
        return {x * stride(), grid().at(x, z).height, z * stride()};
    }
};

// One frame's visible geometry. Each pass groups triangles by material. The
// two writers append; only the submitter clears or uploads these buffers.
struct GroundGeometry {
    std::vector<hr::render::Vertex> vertices;
    std::array<std::vector<std::uint32_t>, 32> indices;
    void check_capacity(unsigned additional_vertices) const {
        if (vertices.size() + additional_vertices > 3'400'000)
            throw std::runtime_error("Terrain exceeds ground mesh budget");
    }
};

// Uploads the level-zero light and normals as mipped maps into surface.
void prepare_ground_maps(GroundSurface& surface, hr::render::IRenderer& renderer);
void append_ground_runs(GroundGeometry& geometry, const GroundSlab& slab);
void append_ground_seams(GroundGeometry& geometry, const GroundSlab& slab);
} // namespace boarder
