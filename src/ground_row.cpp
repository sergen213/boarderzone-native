#include "ground_row.hpp"
#include "ride_forces.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace boarder {
namespace {
using Extended = long double;
using Cell = std::int64_t;
using Weights = std::array<Extended, 4>;
constexpr float sixth = 1.f / 6, two_thirds = 2.f / 3;

struct Basis {
    Weights value, slope;
};

struct RowBlend {
    float value, slope;
};

// The original keeps intermediate x87 expressions live except at explicit
// binary32 stores. The scalar and fractional-row bases differ at those stores.
template<bool Scalar>
Basis cubic_basis(Extended t) {
    const Extended square = t * t, cube = square * t;
    const Extended rounded_square = float(square);
    const Extended basis_square = Scalar ? rounded_square : square;
    const Extended cubic = Extended(float(cube)) * .5L;
    const Extended last = cube * sixth;
    const Extended half = basis_square * .5L, middle = 1.5L * rounded_square;
    return {{{float((sixth - t * .5L) + half - last),
              float(two_thirds - basis_square + cubic),
              float((basis_square + t) * .5L + sixth - cubic), Scalar ? last : float(last)}},
            {{float(t - .5L - half), float(middle - 2 * t), float(t + .5L - middle),
              Scalar ? half : float(half)}}};
}

// Real course coordinates are far inside this range. Keep off-grid indices
// representable even for a very large world-to-control scale.
float index_position(Extended position) {
    return float(std::clamp(position, -0x1p62L, 0x1p62L));
}

Cell nearest_base(float shifted) {
    return Cell(std::nearbyint(shifted - .5f));
}

std::size_t scalar_tap(Cell tap, std::uint32_t count) {
    // The scalar spline compares unsigned taps before testing their sign.
    return std::uint64_t(tap) < count ? std::size_t(tap) : count - 1;
}

struct ScalarAxis {
    std::array<std::size_t, 4> taps;
    Basis basis;
};

ScalarAxis scalar_axis(float position, std::uint32_t count) {
    const float shifted = index_position(Extended(position) - 2);
    const Cell base = nearest_base(shifted);
    return {{{scalar_tap(base, count), scalar_tap(base + 1, count),
              scalar_tap(base + 2, count), scalar_tap(base + 3, count)}},
            cubic_basis<true>(float(Extended(shifted) - base))};
}

GroundSample finish_sample(Extended height, Extended dx, Extended dz, float spacing) {
    const float x = float(dx), z = float(dz);
    const float squared = float(Extended(x) * x + Extended(z) * z + 1);
    if (std::isfinite(squared)) {
        const Extended inverse = ride_inverse_root(squared);
        return {float(height * spacing), {float(x * inverse), float(-inverse), float(z * inverse)}};
    }
    // Large but finite controls can overflow the HTL length argument (e.g.
    // the anomalous Alpine delta). Keep the direction and use a wide norm.
    dx = std::isfinite(x) ? x : dx;
    dz = std::isfinite(z) ? z : dz;
    const Extended inverse = 1 / std::sqrt(dx * dx + dz * dz + 1);
    return {float(height * spacing), {float(dx * inverse), float(-inverse), float(dz * inverse)}};
}

Extended scalar_dot(const Weights& w, const std::array<float, 4>& v) {
    return (w[3] * v[3] + w[2] * v[2]) + (w[0] * v[0] + w[1] * v[1]);
}

void sample_scalar_edge(const HeightField& grid, Cell x, int stride, int z, float reciprocal,
                        std::span<GroundSample> output) {
    if (output.empty()) return;
    const auto downhill = scalar_axis(float(Extended(float(z)) * reciprocal), grid.rows);
    for (auto& sample : output) {
        const auto across = scalar_axis(float(Extended(x) * reciprocal), grid.columns);
        std::array<float, 4> values, slopes;
        for (std::size_t i = 0; i < values.size(); ++i) {
            const float* const row = grid.heights.data() + downhill.taps[i] * grid.columns;
            const std::array<float, 4> taps{row[across.taps[0]] * reciprocal, row[across.taps[1]] * reciprocal,
                                            row[across.taps[2]] * reciprocal, row[across.taps[3]] * reciprocal};
            values[i] = float(scalar_dot(across.basis.value, taps));
            slopes[i] = float(scalar_dot(across.basis.slope, taps));
        }
        sample = finish_sample(float(scalar_dot(downhill.basis.value, values)),
                               scalar_dot(downhill.basis.value, slopes),
                               scalar_dot(downhill.basis.slope, values), grid.spacing);
        x += stride;
    }
}

Extended aligned_value(Extended a, Extended b, Extended c) {
    return (c + a) * sixth + b * two_thirds;
}

RowBlend blend_row(const float* taps, float reciprocal, unsigned phase) {
    const Extended a = float(taps[0] * reciprocal), b = float(taps[1] * reciprocal),
                   c = float(taps[2] * reciprocal);
    if (!phase) return {float(aligned_value(a, b, c)), float((c - a) * .5L)};
    const Extended d = float(taps[3] * reciprocal);
    switch (phase) {
    case 1:
        return {float(((d * (1.f / 384) + c * (121.f / 384)) + b * (235.f / 384)) + a * (27.f / 384)),
                float(((d + 21 * c) - 13 * b) * (1.L / 32) - a * (9.L / 32))};
    case 2:
        // The half-cell value uses tap 2 in both sums, not tap 3 in the outer sum.
        return {float((b + c) * (23.f / 48) + (c + a) * (1.f / 48)),
                float((c - b) * (5.L / 8) + (d - a) * (1.L / 8))};
    default:
        return {float(((d * (27.f / 384) + c * (235.f / 384)) + b * (121.f / 384)) + a * (1.f / 384)),
                float(((9 * d + 13 * c) - 21 * b) * (1.L / 32) - a * (1.L / 32))};
    }
}

using Rows = std::array<const float*, 4>;

void sample_aligned(const Rows& rows, Cell step, float spacing, float reciprocal,
                    std::span<GroundSample> output) {
    Cell column = 0;
    for (auto& sample : output) {
        // The integer-stride dot does not use either result from the fourth row.
        const auto a = blend_row(rows[0] + column, reciprocal, 0);
        const auto b = blend_row(rows[1] + column, reciprocal, 0);
        const auto c = blend_row(rows[2] + column, reciprocal, 0);
        sample = finish_sample(aligned_value(a.value, b.value, c.value), aligned_value(a.slope, b.slope, c.slope),
                               (Extended(c.value) - a.value) * .5L, spacing);
        column += step;
    }
}

template<bool Quarter>
void sample_fractional(const Rows& rows, const Basis& z, float spacing, float reciprocal,
                       std::size_t count, std::span<GroundSample> output) {
    constexpr unsigned period = Quarter ? 4 : 2;
    const auto grouped = count - count % period;
    for (std::size_t i = 0; i < output.size(); ++i) {
        const unsigned phase = Quarter ? i % period + (i >= grouped) : (i % period) * 2;
        std::array<RowBlend, 4> row;
        for (std::size_t j = 0; j < row.size(); ++j) row[j] = blend_row(rows[j] + i / period, reciprocal, phase);
        const auto dot = [&](float RowBlend::*component) {
            if constexpr (Quarter)
                return ((z.value[1] * (row[1].*component) + z.value[3] * (row[3].*component)) +
                        z.value[2] * (row[2].*component)) + z.value[0] * (row[0].*component);
            else
                return ((z.value[1] * (row[1].*component) + z.value[0] * (row[0].*component)) +
                        z.value[3] * (row[3].*component)) + z.value[2] * (row[2].*component);
        };
        const Extended a = z.slope[0] * row[0].value, b = z.slope[1] * row[1].value,
                       c = z.slope[2] * row[2].value, d = z.slope[3] * row[3].value;
        const Extended dz = Quarter || i >= grouped ? ((d + c) + b) + a : ((b + d) + c) + a;
        output[i] = finish_sample(dot(&RowBlend::value), dot(&RowBlend::slope), dz, spacing);
    }
}

void sample_batch(const HeightField& grid, Cell x, int stride, int z, float ratio, float reciprocal,
                  std::span<GroundSample> output) {
    const Extended x_shift = Extended(x) * reciprocal - 2;
    Cell base = Cell(std::nearbyint(index_position(x_shift - .5L)));
    if (Extended(index_position(x_shift)) - base == 1) ++base;

    // The left prelude debits one logical sample per group, even when it emits
    // several probes. Preserve the original partition and only bound its writes.
    auto count = output.size();
    std::size_t prefix = 0;
    if (base < 0) {
        const auto group = std::size_t(std::clamp(1.L / ratio, 1.L, Extended(count)));
        while (base < 0 && count && prefix < output.size()) {
            prefix += std::min(group, output.size() - prefix);
            --count;
            base = Cell(Extended(base) + std::clamp(Extended(ratio), 1.L, 0x1p62L));
        }
        sample_scalar_edge(grid, x, stride, z, reciprocal, output.first(prefix));
        output = output.subspan(prefix);
        if (output.empty()) return;
        x += Cell(prefix) * stride;
    }

    const Extended room = (Extended(grid.columns) - base - 5) / ratio;
    const auto interior = std::size_t(std::clamp(room, 0.L, Extended(count)));
    const auto interior_slots = std::min(interior, output.size());
    if (interior_slots && (ratio >= 1 || ratio == .5f || ratio == .25f)) {
        const float z_shift = index_position(std::max(0.L, Extended(z) * reciprocal - 2));
        Cell row = nearest_base(z_shift);
        Extended fraction = Extended(z_shift) - row;
        if (fraction == 1) {
            ++row;
            fraction = 0;
        }
        const auto last = Cell(grid.rows) - 1;
        row = std::clamp(row, Cell(0), last);
        Rows rows;
        // The five-control right margin in the partition keeps all four
        // horizontal taps in the same row, even for a fractional remainder.
        for (std::size_t i = 0; i < rows.size(); ++i) {
            // Avoid the original unsigned rows-2/rows-3 underflow on tiny grids.
            const auto index = std::size_t(std::min(row + Cell(i), last));
            rows[i] = grid.heights.data() + index * grid.columns + base;
        }
        if (ratio >= 1) {
            sample_aligned(rows, Cell(ratio), grid.spacing, reciprocal, output.first(interior_slots));
        } else {
            const auto basis = cubic_basis<false>(fraction);
            const auto samples = output.first(interior_slots);
            if (ratio == .5f) sample_fractional<false>(rows, basis, grid.spacing, reciprocal, interior, samples);
            else sample_fractional<true>(rows, basis, grid.spacing, reciprocal, interior, samples);
        }
    }
    const auto right = room <= -1 ? count : interior;
    sample_scalar_edge(grid, x + Cell(right) * stride, stride, z, reciprocal, output.subspan(interior_slots));
}
} // namespace

void sample_ground_row(const HeightField& grid, int x, int stride, int z, std::span<GroundSample> output) {
    if (output.empty()) return;
    const float reciprocal = float(1.L / grid.spacing);
    const float ratio = float(Extended(stride) / grid.spacing);
    while (!output.empty()) {
        const auto count = std::min<std::size_t>(output.size(), 256);
        sample_batch(grid, x, stride, z, ratio, reciprocal, output.first(count));
        output = output.subspan(count);
    }
}
} // namespace boarder
