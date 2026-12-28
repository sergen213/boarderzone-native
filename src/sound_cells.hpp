#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <glm/vec3.hpp>

namespace boarder {
struct SoundCells {
    std::array<std::uint32_t, 8> ids;
    unsigned count;
};

namespace sound_cell_detail {
// G 10006762 / 10006d64: split the stock root nine times, regardless
// of whether the incoming member is a fixed or a moving stock sound.
constexpr unsigned depth = 9;
constexpr unsigned axis_cells = 1u << depth;
constexpr float scene_min = -4096.f;
constexpr std::array<float, 3> leaf_width{16.f, 19.71875f, 16.f};
constexpr float observer_radius = 100.f;
constexpr float rider_radius = 2.f;
constexpr float placement_radius = .1f;

constexpr float face(unsigned axis, unsigned index) {
    return scene_min + leaf_width[axis] * float(index);
}

struct LeafSpan {
    unsigned first, past;
};

// Divide only after clipping. Resolve the open endpoints against the
// exact faces, rather than letting rounding in the quotient decide a tie.
inline unsigned boundary(float value, unsigned axis, bool past) {
    if (value <= scene_min) return 0;
    if (value >= face(axis, axis_cells)) return axis_cells;
    const auto cell = unsigned((double(value) - scene_min) / leaf_width[axis]);
    const float start = face(axis, cell);
    return past ? cell + unsigned(value > start) : cell - unsigned(value < start);
}

inline LeafSpan leaf_span(float low, float high, unsigned axis) {
    return {boundary(low, axis, false), boundary(high, axis, true)};
}
} // namespace sound_cell_detail

inline SoundCells rider_sound_cells(glm::vec3 position) {
    using namespace sound_cell_detail;
    const auto x = leaf_span(position.x - rider_radius, position.x + rider_radius, 0);
    const auto y = leaf_span(position.y - rider_radius, position.y + rider_radius, 1);
    const auto z = leaf_span(position.z - rider_radius, position.z + rider_radius, 2);
    // The diameter is smaller than one leaf on all three axes: at most
    // two indices per axis, and no resident can stop at an internal node.
    SoundCells cells{};
    for (auto k = z.first; k < z.past; ++k)
        for (auto j = y.first; j < y.past; ++j)
            for (auto i = x.first; i < x.past; ++i)
                cells.ids[cells.count++] = i | (j << depth) | (k << (2 * depth));
    return cells;
}

// G US 10109fa4 / EU 10109f04 and both 100077d0. Numeric order is
// encounter order; gaps in the keys do not require any empty tree nodes.
inline std::optional<std::uint32_t> sound_cell_order(std::uint32_t id, glm::vec3 eye) {
    using namespace sound_cell_detail;
    constexpr unsigned mask = axis_cells - 1;
    const std::array<unsigned, 3> cell{id & mask, (id >> depth) & mask, id >> (2 * depth)};
    const auto low = eye - observer_radius;
    const auto high = eye + observer_radius;
    for (unsigned axis = 0; axis < 3; ++axis)
        if (high[axis] <= face(axis, cell[axis]) || low[axis] >= face(axis, cell[axis] + 1)) return std::nullopt;

    std::uint32_t key = 0;
    bool covered = false;
    for (unsigned bit = depth; bit-- > 0;) {
        // HTL 10008eb0: set octant bits choose lower, not upper, halves.
        const unsigned lower_first = ((cell[0] >> bit) & 1u) | (((cell[1] >> bit) & 1u) << 1) |
                                     (((cell[2] >> bit) & 1u) << 2);
        const unsigned octant = 7 - lower_first;
        // At depths 1..5 the cell is wider than the eye box. With no
        // internal residents, every child at those levels is deferred.
        if (bit > 3) {
            key = (key << 3) | lower_first;
        } else if (bit == 0) {
            key = (key << 3) | (covered ? lower_first : octant);
        } else if (covered) {
            key = (key << 4) | lower_first;
        } else {
            const unsigned width = 1u << bit;
            covered = true;
            for (unsigned axis = 0; axis < 3; ++axis) {
                const unsigned start = cell[axis] & ~(width - 1);
                if (low[axis] > face(axis, start) || high[axis] < face(axis, start + width)) {
                    covered = false;
                    break;
                }
            }
            // A partial parent drains covered children in ascending
            // octant order before taking the other children off the LIFO.
            key = (key << 4) | (covered ? octant : 8 + lower_first);
        }
    }
    return key;
}
} // namespace boarder
