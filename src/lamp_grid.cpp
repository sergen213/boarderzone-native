#include "lamp_grid.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <stdexcept>

namespace boarder {
namespace {
constexpr unsigned max_entries = 4 * 1024 * 1024;

std::vector<float> boundaries(float low, float high) {
    std::vector<float> result{low};
    for (;;) {
        // G 1004a04e/1004a131: store a float edge for the next cell,
        // but compare the unrounded sum to decide whether it exists.
        const double next = double(low) + 10;
        if (!(float(next) > low) || result.size() > 65536) throw std::runtime_error("Lamp grid extent too large");
        low = float(next);
        result.push_back(low);
        if (next >= high) return result;
    }
}

struct Interval { unsigned begin, end; };
Interval intersect(const std::vector<float>& edges, float low, float high) {
    // G 10049ba0 includes both cells at a shared edge.
    const auto first = std::lower_bound(edges.begin() + 1, edges.end(), low);
    const auto past = std::upper_bound(edges.begin(), edges.end() - 1, high);
    return {unsigned(first - edges.begin() - 1), unsigned(past - edges.begin())};
}

unsigned cell(float position, float origin) {
    // G 1004a6e0, 1004a73b spill the biased value before FISTP. Floor
    // disagrees at exact boundaries, particularly at 10 and 30 units.
    return unsigned(std::nearbyint(float((double(position) - origin) * .1f - .5f)));
}
} // namespace

LampGrid::LampGrid(std::span<const Lamp> lamps) {
    if (lamps.empty()) return;
    if (lamps.size() > max_entries) throw std::runtime_error("Too many course lights");
    Row bounds;
    front_ = bounds.left;
    back_ = bounds.right;
    for (const auto& lamp : lamps) {
        if (!std::isfinite(lamp.range) || !std::isfinite(lamp.x) || !std::isfinite(lamp.z) ||
            (lamp.range != 0 && !(lamp.x - lamp.range < lamp.x + lamp.range &&
                                  lamp.z - lamp.range < lamp.z + lamp.range)))
            throw std::runtime_error("Invalid lamp grid bounds");
        bounds.left = std::min(bounds.left, lamp.x - lamp.range);
        bounds.right = std::max(bounds.right, lamp.x + lamp.range);
        front_ = std::min(front_, lamp.z - lamp.range);
        back_ = std::max(back_, lamp.z + lamp.range);
    }
    // G 10049e30 enters both loops only for a strictly positive span.
    // Within a larger grid, point-sized lamps still intersect cells.
    if (bounds.left == bounds.right || front_ == back_) return;
    const auto columns = boundaries(bounds.left, bounds.right);
    const auto rows = boundaries(front_, back_);
    rows_.resize(rows.size() - 1);
    struct Coverage { Interval x, z; };
    std::vector<Coverage> coverage;
    coverage.reserve(lamps.size());
    std::size_t entries = 0;
    for (const auto& lamp : lamps) {
        const float left = lamp.x - lamp.range, right = lamp.x + lamp.range;
        const auto x = intersect(columns, left, right);
        const auto z = intersect(rows, lamp.z - lamp.range, lamp.z + lamp.range);
        entries += std::size_t(x.end - x.begin) * (z.end - z.begin);
        if (entries > max_entries) throw std::runtime_error("Excessive lamp grid overlap");
        coverage.push_back({x, z});
        for (auto r = z.begin; r < z.end; ++r) {
            auto& row = rows_[r];
            // G 10049cb0/10049d10: trim empty outer cells. Lookup starts
            // at the leftmost lamp edge, not the insertion cell boundary.
            row.left = std::min(row.left, left);
            row.right = std::max(row.right, right);
        }
    }
    std::vector<unsigned> starts(rows_.size());
    unsigned cells = 0;
    for (std::size_t i = 0; i < rows_.size(); ++i) {
        auto& row = rows_[i];
        if (row.left > row.right) continue;
        const auto x = intersect(columns, row.left, row.right);
        starts[i] = x.begin;
        row.first = cells;
        row.count = x.end - x.begin;
        cells += row.count;
        if (cells > max_entries) throw std::runtime_error("Excessive lamp grid size");
    }
    const auto visit = [&](const Coverage& area, auto consume) {
        for (auto z = area.z.begin; z < area.z.end; ++z) {
            const auto start = rows_[z].first + (area.x.begin - starts[z]);
            for (auto i = 0u; i < area.x.end - area.x.begin; ++i) consume(start + i);
        }
    };
    // Count, then fill backwards from the exclusive ends. No allocation
    // per cell, and no reordering of the floating-point additions.
    offsets_.resize(cells + 1);
    for (const auto& area : coverage) visit(area, [&](unsigned i) { ++offsets_[i]; });
    std::partial_sum(offsets_.begin(), offsets_.end(), offsets_.begin());
    indices_.resize(entries);
    for (unsigned id = unsigned(coverage.size()); id-- > 0;)
        visit(coverage[id], [&](unsigned i) { indices_[--offsets_[i]] = id; });
}

std::span<const std::uint32_t> LampGrid::at(float x, float z) const {
    if (rows_.empty() || !(front_ <= z && z <= back_)) return {};
    const auto r = cell(z, front_);
    if (r >= rows_.size()) return {};
    const auto& row = rows_[r];
    if (!(row.left <= x && x <= row.right)) return {};
    const auto column = cell(x, row.left);
    if (column >= row.count) return {};
    const auto i = row.first + column;
    return std::span(indices_).subspan(offsets_[i], offsets_[i + 1] - offsets_[i]);
}
} // namespace boarder
