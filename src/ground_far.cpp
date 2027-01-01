#include "ground_far.hpp"
#include "ground_draw.hpp"
#include "light_occlusion.hpp"

#include <algorithm>
#include <limits>

namespace boarder {
namespace {
using hr::render::Vertex;

constexpr unsigned quad_indices = 6;

// The sphere around a set of vertices, rounded outward as for the other slabs.
struct Bounds {
    glm::vec3 low{std::numeric_limits<float>::infinity()}, high{-std::numeric_limits<float>::infinity()};
    void add(glm::vec3 position) {
        low = glm::min(low, position);
        high = glm::max(high, position);
    }
    glm::vec3 center() const { return (glm::dvec3(low) + glm::dvec3(high)) * .5; }
    float radius() const {
        if (low.x > high.x) return 0;
        const auto middle = glm::dvec3(center());
        return float(glm::length(glm::max(glm::dvec3(high) - middle, middle - glm::dvec3(low))));
    }
};

void upload(hr::render::IRenderer& renderer, hr::render::MeshHandle& handle, std::span<const Vertex> vertices,
            std::span<const std::uint32_t> indices, bool dynamic, const char* label) {
    if (handle) {
        renderer.updateMesh(handle, vertices, indices);
        return;
    }
    hr::render::MeshDesc desc;
    desc.vertices = vertices;
    desc.indices = indices;
    desc.dynamic = desc.retainUpdates = dynamic;
    desc.debugName = label;
    handle = renderer.createMesh(desc);
    if (!handle) throw std::runtime_error("Cannot upload ground mesh");
}
} // namespace

std::size_t GroundFar::ordinal(unsigned row, unsigned column) const {
    const unsigned top = row - row % tile_cells, left = column - column % tile_cells;
    const unsigned height = std::min(tile_cells, cell_rows_ - top), width = std::min(tile_cells, columns_ - left);
    return std::size_t(top) * columns_ + std::size_t(left) * height + (row - top) * width + (column - left);
}

void GroundFar::build(hr::render::IRenderer& renderer, const GroundSurface& surface) {
    const auto& grid = surface.levels[2];
    columns_ = grid.columns;
    cell_rows_ = grid.rows;
    const unsigned stride = unsigned(surface.step) * 4;
    const std::size_t cells = std::size_t(columns_) * cell_rows_;

    // Nothing is clipped, and from far above every quad passes the strip
    // writer's facing probes. The GPU clips and culls what a camera misses.
    glm::mat4 unclipped(0.f);
    unclipped[3][3] = 1;
    constexpr glm::vec3 overhead(0, -1e8f, 0);

    GroundGeometry scratch;
    GroundBand band{2, {}};
    std::array<std::vector<std::uint32_t>, 32> passes;
    for (unsigned top = 0; top < cell_rows_; top += tile_cells) {
        for (unsigned left = 0; left < columns_; left += tile_cells) {
            const unsigned right = std::min(columns_, left + tile_cells), bottom = std::min(cell_rows_, top + tile_cells);
            band.rows.clear();
            for (unsigned row = top; row < bottom; ++row)
                band.rows.push_back({int(row * stride), int(left * stride), int(right * stride)});
            scratch.vertices.clear();
            for (auto& indices : scratch.indices) indices.clear();
            for (unsigned i = 0; i < band.rows.size(); ++i) {
                if (const auto slab = clip_ground_slab(surface, band, i, overhead, unclipped))
                    append_ground_runs(scratch, *slab);
            }
            const auto base = std::uint32_t(vertices_.size());
            Bounds bounds;
            for (const auto& vertex : scratch.vertices) bounds.add(vertex.position);
            tile_bounds_.push_back({bounds.center(), bounds.radius()});
            vertices_.insert(vertices_.end(), scratch.vertices.begin(), scratch.vertices.end());
            for (unsigned pass = 0; pass < passes.size(); ++pass) {
                const auto& indices = scratch.indices[pass];
                if (indices.empty()) continue;
                auto& starts = starts_[pass];
                if (starts.empty()) starts.reserve(cells + 1);
                // The runs write rows top to bottom and cells left to right,
                // so each pass's quads already follow the cell ordinals.
                for (std::size_t quad = 0; quad < indices.size(); quad += quad_indices) {
                    // The second corner of a quad is the cell's own (column, row) sample.
                    const auto corner = scratch.vertices[indices[quad + 1]].position;
                    const auto cell = ordinal(unsigned(corner.z) / stride, unsigned(corner.x) / stride);
                    starts.resize(std::max(starts.size(), cell + 1), std::uint32_t(passes[pass].size()));
                    for (unsigned i = 0; i < quad_indices; ++i) passes[pass].push_back(base + indices[quad + i]);
                }
            }
        }
    }
    std::size_t total = 0;
    for (const auto& indices : passes) total += indices.size();
    indices_.reserve(total);
    for (unsigned pass = 0; pass < passes.size(); ++pass) {
        auto& starts = starts_[pass];
        if (passes[pass].empty()) continue;
        starts.resize(cells + 1, std::uint32_t(passes[pass].size()));
        for (auto& start : starts) start += std::uint32_t(indices_.size());
        indices_.insert(indices_.end(), passes[pass].begin(), passes[pass].end());
    }
    if (!indices_.empty()) upload(renderer, tiles_, vertices_, indices_, false, "Far course ground");
}

void GroundFar::select_tiles(LightOcclusion& occlusion) {
    for (auto& ranges : tile_ranges_) ranges.clear();
    edge_cells_.clear();
    for (std::size_t first = 0; first < spans_.size();) {
        const unsigned tile_row = spans_[first].row / tile_cells, top = tile_row * tile_cells;
        const unsigned height = std::min(tile_cells, cell_rows_ - top);
        unsigned left = 0, right = columns_;
        std::size_t last = first;
        for (; last < spans_.size() && spans_[last].row / tile_cells == tile_row; ++last) {
            left = std::max(left, spans_[last].left);
            right = std::min(right, spans_[last].right);
        }
        // Columns covered by whole tiles: every cell row must hold them.
        unsigned covered_left = 0, covered_right = 0;
        if (last - first == height) {
            covered_left = (left + tile_cells - 1) / tile_cells * tile_cells;
            covered_right = right == columns_ ? columns_ : right / tile_cells * tile_cells;
            if (covered_right <= covered_left) covered_left = covered_right = 0;
        }
        for (; first < last; ++first) {
            const auto span = spans_[first];
            if (covered_right) {
                if (span.left < covered_left) edge_cells_.push_back({span.row, span.left, covered_left});
                if (covered_right < span.right) edge_cells_.push_back({span.row, covered_right, span.right});
            } else {
                edge_cells_.push_back(span);
            }
        }
        if (!covered_right) continue;
        const std::size_t begin = std::size_t(top) * columns_ + std::size_t(covered_left) * height;
        const std::size_t end = begin + std::size_t(covered_right - covered_left) * height;
        const unsigned tiles_across = (columns_ + tile_cells - 1) / tile_cells;
        for (unsigned pass = 0; pass < starts_.size(); ++pass) {
            const auto& starts = starts_[pass];
            if (starts.empty() || starts[begin] == starts[end]) continue;
            auto& ranges = tile_ranges_[pass];
            // Full-width tile rows follow each other in the buffer: one draw.
            if (!ranges.empty() && ranges.back().first + ranges.back().count == starts[begin])
                ranges.back().count += starts[end] - starts[begin];
            else
                ranges.push_back({starts[begin], starts[end] - starts[begin]});
            if (!occlusion.enabled) continue;
            for (unsigned column = covered_left; column < covered_right; column += tile_cells) {
                const auto cell = std::size_t(top) * columns_ + std::size_t(column) * height;
                const auto next = cell + std::size_t(std::min(tile_cells, columns_ - column)) * height;
                const auto& bounds = tile_bounds_[std::size_t(tile_row) * tiles_across + column / tile_cells];
                if (starts[cell] != starts[next])
                    occlusion.submit_terrain(vertices_, std::span(indices_).subspan(starts[cell],
                        starts[next] - starts[cell]), bounds.center, bounds.radius);
            }
        }
    }
}

void GroundFar::rebuild_edge(hr::render::IRenderer& renderer) {
    edge_vertices_.clear();
    edge_indices_.clear();
    edge_blockers_.clear();
    for (unsigned pass = 0; pass < starts_.size(); ++pass) {
        const auto& starts = starts_[pass];
        const auto pass_begin = std::uint32_t(edge_indices_.size());
        if (!starts.empty()) {
            for (const auto span : edge_cells_) {
                const auto span_begin = std::uint32_t(edge_indices_.size());
                Bounds bounds;
                // Cells of one row are consecutive only within a tile.
                for (unsigned column = span.left; column < span.right;) {
                    const unsigned next = std::min(span.right, column - column % tile_cells + tile_cells);
                    const auto cell = ordinal(span.row, column);
                    for (auto quad = starts[cell]; quad < starts[cell + (next - column)]; quad += quad_indices) {
                        const auto base = std::uint32_t(edge_vertices_.size());
                        for (const unsigned corner : {0u, 1u, 2u, 5u}) {
                            edge_vertices_.push_back(vertices_[indices_[quad + corner]]);
                            bounds.add(edge_vertices_.back().position);
                        }
                        for (const unsigned corner : {0u, 1u, 2u, 2u, 1u, 3u})
                            edge_indices_.push_back(base + corner);
                    }
                    column = next;
                }
                const auto count = std::uint32_t(edge_indices_.size()) - span_begin;
                if (count) edge_blockers_.push_back({{span_begin, count}, {bounds.center(), bounds.radius()}});
            }
        }
        edge_ranges_[pass] = {pass_begin, std::uint32_t(edge_indices_.size()) - pass_begin};
    }
    if (!edge_indices_.empty())
        upload(renderer, edge_, edge_vertices_, edge_indices_, true, "Far course ground edge");
}

void GroundFar::prepare(hr::render::IRenderer& renderer, const GroundSurface& surface, const GroundBand& band,
                        glm::vec3 eye, const glm::mat4& clip_from_world, LightOcclusion& occlusion) {
    if (!columns_) build(renderer, surface);
    spans_.clear();
    for (unsigned i = 0; i < band.rows.size(); ++i) {
        // The same cells the strip writer would take from each row.
        if (const auto slab = clip_ground_slab(surface, band, i, eye, clip_from_world))
            spans_.push_back({slab->top, slab->left, slab->right});
    }
    select_tiles(occlusion);
    if (edge_cells_ != previous_edge_cells_) {
        rebuild_edge(renderer);
        previous_edge_cells_ = edge_cells_;
    }
    if (occlusion.enabled) {
        for (const auto& [range, bounds] : edge_blockers_)
            occlusion.submit_terrain(edge_vertices_, std::span(edge_indices_).subspan(range.first, range.count),
                                     bounds.center, bounds.radius);
    }
}
} // namespace boarder
