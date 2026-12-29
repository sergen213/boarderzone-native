#include "ground_bands.hpp"
#include "ground_strip.hpp"

#include <algorithm>
#include <cmath>
#include <glm/geometric.hpp>

namespace boarder {
namespace {
struct SampleIndex {
    int x, z;
};

// G 100aff40 starts with the middle sample, then tries the first and
// final samples if it needs a partner. In particular, it reads raw IDs.
unsigned partner(unsigned base, MaterialBlend sample) {
    if (sample.first_weight == 255) return sample.first;
    if (sample.first == base) return sample.second;
    if (sample.second == base) return sample.first;
    return sample.first_weight >= 128 ? sample.first : sample.second;
}

std::array<unsigned, 2> weights(unsigned base, unsigned overlay, MaterialBlend sample) {
    if (base == overlay) return {255, 0};
    if (sample.first == base) return {sample.first_weight, 255 - sample.first_weight};
    if (sample.second == base) return {sample.second_weight, 255 - sample.second_weight};
    if (sample.first == overlay) return {0, sample.first_weight};
    if (sample.second == overlay) return {0, sample.second_weight};
    return {0, 0};
}

std::uint32_t seam_color(const GroundSlab& slab, unsigned x, unsigned z) {
    const auto& light = slab.surface.levels[1];
    if (slab.band.level == 1) return light.at(x, z).color;
    // 100ae430/100adff0: the four-unit bank rounds X to nearest even,
    // but fills the color row at the sample's actual Z.
    const unsigned column = (x >> 1) + ((x & 3) == 3);
    const unsigned row = z >> 1;
    if (!(z & 1)) return light.at(column, row).color;
    return slab.surface.seam_colors[std::size_t(row) * (light.columns + 1) + column];
}
} // namespace

void append_ground_seams(GroundGeometry& geometry, const GroundSlab& slab) {
    const auto level = slab.band.level;
    if (slab.surface.step != 2 || level >= 2 || slab.surface.levels[level + 1].points.empty()) return;

    const auto& rows = slab.band.rows;
    const auto& current = rows[slab.row];
    const auto& grid = slab.grid();
    const int step = 2 << level;
    const int depth = 8 / step;
    const int width = (current.right - current.left) / step + 1;
    const int left = current.left / step, top = current.z / step;
    const auto emit = [&](SampleIndex first, SampleIndex middle, SampleIndex last) {
        const std::array corners{first, middle, last};
        for (const auto [x, z] : corners)
            if (x < int(slab.left) || x > int(slab.right) || z < int(slab.top) || z > int(slab.bottom)) return;
        const std::array positions{slab.position(first.x, first.z), slab.position(middle.x, middle.z),
                                   slab.position(last.x, last.z)};
        const glm::dvec3 a(positions[0]), b(positions[1]), c(positions[2]);
        // G 100aff40 takes (last - first) x (middle - first) and stores
        // it to three floats before testing (first - eye) against it.
        const glm::vec3 face(glm::cross(c - a, b - a));
        if (!(glm::dot(a - glm::dvec3(slab.eye), glm::dvec3(face)) > 0)) return;
        const double rise = b.y - (a.y + c.y) * .5;
        if (!(rise >= 0)) return;

        std::array<MaterialBlend, 3> paint;
        std::array<std::uint32_t, 3> colors;
        for (unsigned i = 0; i < corners.size(); ++i) {
            const auto [x, z] = corners[i];
            paint[i] = grid.seam_paint.empty() ? MaterialBlend{0, 0, 255, 0}
                     : grid.seam_paint[std::size_t(z) * (grid.columns + 1) + x];
            colors[i] = seam_color(slab, x, z);
        }
        const unsigned base = paint[1].first;
        unsigned overlay = paint[1].second;
        if (paint[1].first_weight == 255) {
            overlay = partner(base, paint[0]);
            if (overlay == base) overlay = partner(base, paint[2]);
        }
        const std::array corner_weights{weights(base, overlay, paint[0]), weights(base, overlay, paint[1]),
                                        weights(base, overlay, paint[2])};
        const std::array materials{base, overlay};
        geometry.check_capacity(6);
        for (unsigned pass = 0; pass < materials.size(); ++pass) {
            const auto id = materials[pass];
            const auto& material = slab.surface.palette[id];
            // 100b05b3..100b060f and 100b07d1..100b08d6: both UV axes
            // advance by the same factors, unrelated to the edge's axis.
            // V uses the patch phase, including on the final and side edges.
            const glm::vec2 seed(std::fmod(a.x * material.scale.x + material.offset.x, 1.),
                                 std::fmod((double(current.z) + step) * material.scale.y + material.offset.y, 1.));
            const glm::vec2 delta = material.scale * float(step);
            const auto advance = [&](float factor) {
                return glm::vec2(glm::dvec2(seed) + glm::dvec2(delta) * double(factor));
            };
            const std::array uv{seed, advance(float(rise)), advance(2.f)};
            const auto start = std::uint32_t(geometry.vertices.size());
            for (unsigned i = 0; i < corners.size(); ++i) {
                auto& v = geometry.vertices.emplace_back();
                v.position = positions[i];
                v.normal = grid.at(corners[i].x, corners[i].z).normal;
                v.color = ground_tint(colors[i], corner_weights[i][pass]);
                v.uv0 = uv[i];
                v.uv1.y = corner_weights[i][pass] / 256.f;
            }
            auto& indices = geometry.indices[pass * 16 + id];
            indices.insert(indices.end(), {start, start + 1, start + 2});
        }
    };

    // Select from the original rectangle before checking the individual
    // samples against the course. A clipped rectangle gains no new edges.
    const int right = left + width - 1, bottom = top + depth;
    for (int r = top; r + 2 <= bottom; r += 2) emit({left, r}, {left, r + 1}, {left, r + 2});
    for (int r = top; r + 2 <= bottom; r += 2) emit({right, r + 2}, {right, r + 1}, {right, r});

    const auto edge = [&](int begin, int end, bool final) {
        end = std::min(end, width);
        for (int i = begin; i + 2 < end; i += 2) {
            const int x = left + i;
            if (final) emit({x, bottom}, {x + 1, bottom}, {x + 2, bottom});
            else emit({x + 2, top}, {x + 1, top}, {x, top});
        }
    };
    const auto exposed = [&](const GroundSpan& neighbor, bool final) {
        edge(0, (neighbor.left - current.left) / step + 1, final);
        const int start = (neighbor.right - current.left) / step;
        if (start >= 0) edge(start, start + (current.right - neighbor.right) / step + 1, final);
    };
    if (!slab.row) edge(0, width, false);
    else exposed(rows[slab.row - 1], false);
    if (slab.row + 2 >= rows.size()) edge(0, width, true);
    // The original also checks the lookahead after its full-width branch.
    // Only collected scans have a defined lookahead value.
    if (slab.row + 1 < rows.size()) exposed(rows[slab.row + 1], true);
}
} // namespace boarder
