#include "ground_bands.hpp"
#include "ground_strip.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <span>

namespace boarder {
namespace {
constexpr unsigned max_row_samples = 400;
constexpr unsigned strip_list_columns = 128;
using ClipRow = std::array<std::uint8_t, max_row_samples>;

std::uint8_t clip_word(const GroundSlab& slab, unsigned x, unsigned z) {
    const auto point = slab.clip_from_world * glm::vec4(slab.position(x, z), 1);
    return (point.x < -point.w ? 1 : 0) | (point.x > point.w ? 2 : 0) |
           (point.y < -point.w ? 4 : 0) | (point.y > point.w ? 8 : 0) |
           (point.z < -point.w ? 16 : 0) | (point.z > point.w ? 32 : 0);
}

struct Columns {
    unsigned first, end;
};

// G 100afcf3..100afdac: find a common range before starting any subrow.
// Use only adjacent words from the same row, never the next scratch word.
Columns trimmed_columns(const GroundSlab& slab) {
    const unsigned width = slab.right - slab.left + 1;
    unsigned first = width, last = 0;
    for (unsigned z = slab.top; z <= slab.bottom; ++z) {
        const auto mask = [&](unsigned column) { return clip_word(slab, slab.left + column, z); };
        if (first) {
            auto before = mask(0);
            if (!before) first = 0;
            else {
                const auto limit = std::min(first, width - 2);
                for (unsigned i = 0; i < limit; ++i) {
                    const auto after = mask(i + 1);
                    if (before != after) {
                        first = i;
                        break;
                    }
                    before = after;
                }
            }
        }
        if (last < width - 1) {
            auto after = mask(width - 1);
            if (!after) last = width - 1;
            else {
                for (unsigned i = width - 1; i > last; --i) {
                    const auto before = mask(i - 1);
                    if (before != after) {
                        last = std::max(last, i - 1);
                        break;
                    }
                    after = before;
                }
            }
        }
        if (first == 0 && last == width - 1) break;
    }
    if (first) --first;
    const unsigned end = std::min(last + 2, width);
    if (end == first) return {slab.left, slab.right + 1};
    return {slab.left + first, slab.left + end};
}

struct StripUV {
    float u, v, du, dv;
};

class RowPhase {
    const GroundSlab& slab_;
    const float stride_;
    unsigned z_, ready_ = 0;
    std::array<glm::vec2, 16> step_;
    std::array<float, 16> v_;

    double lattice(double world) const { return std::ceil(world / stride_); }

    void start(unsigned id, const GroundPaletteEntry& material) {
        const auto& rows = slab_.band.rows;
        const double first_z = (lattice(rows.front().z) + 1) * stride_;
        const auto step = material.scale * stride_;
        float phase = std::fmod(first_z * material.scale.y + material.offset.y, 1.);
        // G 100af2dd/100af43b, 100b0eb0: wrap once at the band's first
        // current sample, then add in row order. Width-rejected rows advance
        // the whole slab at once (100b13cb).
        for (unsigned i = 0; i <= slab_.row; ++i) {
            const auto& row = rows[i];
            const double top = lattice(row.z);
            const bool current = i == slab_.row;
            const double end = current ? z_ - 1. : lattice(double(row.z) + 8);
            const auto advance = static_cast<unsigned>(end - top);
            if (!current && (row.left > row.right || lattice(row.right) - lattice(row.left) + 1 > max_row_samples))
                phase = float(phase + double(advance) * step.y);
            else
                for (unsigned n = 0; n < advance; ++n) phase += step.y;
        }
        step_[id] = step;
        v_[id] = phase;
        ready_ |= 1u << id;
    }

public:
    explicit RowPhase(const GroundSlab& slab) : slab_(slab), stride_(slab.stride()), z_(slab.top + 1) {}

    StripUV seed(unsigned id, float x) {
        const auto& material = slab_.surface.palette[id];
        if (!(ready_ & (1u << id))) start(id, material);
        // G 100b0df0, 100b0e50. The renderer adds the animated offset.
        const float u = std::fmod(double(x) * material.scale.x + material.offset.x, 1.);
        return {u, v_[id], step_[id].x, step_[id].y};
    }

    void advance() {
        ++z_;
        for (auto bits = ready_; bits; bits &= bits - 1) {
            const unsigned id = std::countr_zero(bits);
            v_[id] += step_[id].y;
        }
    }
};

struct StripRows {
    const GroundSlab& slab;
    unsigned first, z;
    float stride;
    std::span<const GroundPoint> current, previous;
    std::span<const std::uint8_t> current_clip, previous_clip;

    float x(unsigned column) const { return (first + column) * stride; }
    glm::vec3 current_position(unsigned column) const { return {x(column), current[column].height, z * stride}; }
    glm::vec3 previous_position(unsigned column) const { return {x(column), previous[column].height, (z - 1) * stride}; }
    unsigned clips(unsigned column) const { return current_clip[column] | previous_clip[column]; }
    unsigned shared_clip(unsigned column) const { return current_clip[column] & previous_clip[column]; }

    bool faces_camera(unsigned left) const {
        // G 100b22bf/100b230e and 100b2ae8/100b2b37: two ordered,
        // strictly positive cross/dot tests on the actual strip diagonal.
        const auto a = current_position(left), b = previous_position(left);
        const auto c = current_position(left + 1), d = previous_position(left + 1);
        return glm::dot(glm::cross(c - a, b - a), b - slab.eye) > 0 ||
               glm::dot(glm::cross(d - c, b - c), c - slab.eye) > 0;
    }
};

void append_vertex(GroundGeometry& geometry, const GroundPoint& point, glm::vec3 position,
                   glm::vec2 uv, unsigned weight = 256) {
    auto& vertex = geometry.vertices.emplace_back();
    vertex.position = position;
    vertex.normal = point.normal;
    vertex.color = weight == 256 ? point.color : ground_tint(point.color, weight);
    vertex.uv0 = uv;
    // Only take skylight out of this paint's share of the prelit color.
    // The X component belongs to the independent powder displacement.
    vertex.uv1.y = weight / 256.f;
}

void append_quad_indices(std::vector<std::uint32_t>& indices, unsigned first, unsigned next) {
    indices.insert(indices.end(), {first, first + 1, next, next, first + 1, next + 1});
}

// Both strip lists and indexed boundaries serialize current, previous at
// each column. Expand lists to triangles without joining the 128-column lists.
void append_ribbon(GroundGeometry& geometry, const StripRows& rows, unsigned first, unsigned end,
                   GroundPair pair, bool mixed, StripUV base, StripUV overlay, bool boundary = false) {
    const unsigned vertex_stride = mixed ? 4 : 2;
    auto& base_indices = geometry.indices[pair.base];
    auto& overlay_indices = geometry.indices[16 + pair.overlay];
    for (unsigned chunk = first; chunk + 1 < end; chunk += strip_list_columns) {
        const unsigned last = std::min(end, chunk + strip_list_columns);
        geometry.check_capacity((last - chunk) * vertex_stride);
        const unsigned start = geometry.vertices.size();
        for (unsigned column = chunk; column < last; ++column) {
            const auto& current = rows.current[column];
            const auto& previous = rows.previous[column];
            const auto cp = rows.current_position(column), pp = rows.previous_position(column);
            // The clipped quad seeds at its right column and subtracts once
            // at the left (100b19e5..1ac6), retaining that exact right seed.
            const bool boundary_left = boundary && column == first;
            const float u = boundary_left ? base.u - base.du : base.u;
            if (mixed) {
                const auto weights = [&](MaterialBlend sample) {
                    return pair.base == pair.overlay ? std::array<unsigned, 2>{255, 0} : pair.weights(sample);
                };
                const auto cw = weights(current.paint), pw = weights(previous.paint);
                append_vertex(geometry, current, cp, {u, base.v}, cw[0]);
                append_vertex(geometry, previous, pp, {u, base.v - base.dv}, pw[0]);
                const float overlay_u = boundary_left ? overlay.u - overlay.du : overlay.u;
                append_vertex(geometry, current, cp, {overlay_u, overlay.v}, cw[1]);
                append_vertex(geometry, previous, pp, {overlay_u, overlay.v - overlay.dv}, pw[1]);
            } else {
                append_vertex(geometry, current, cp, {u, base.v});
                append_vertex(geometry, previous, pp, {u, base.v - base.dv});
            }
            if (!boundary) {
                base.u += base.du;
                if (mixed) overlay.u += overlay.du;
            }
            if (column != chunk) {
                const unsigned next = start + (column - chunk) * vertex_stride;
                append_quad_indices(base_indices, next - vertex_stride, next);
                if (mixed) append_quad_indices(overlay_indices, next - vertex_stride + 2, next + 2);
            }
        }
    }
}

void append_boundary(GroundGeometry& geometry, const StripRows& rows, RowPhase& phase, unsigned right) {
    const unsigned left = right - 1;
    if (rows.shared_clip(left) & rows.shared_clip(right)) return;
    const auto pair = GroundPair::choose(rows.current[left].paint, rows.current[right].paint,
                                         rows.previous[left].paint, rows.previous[right].paint);
    const bool mixed = pair.base != pair.overlay;
    if (!mixed && rows.slab.surface.palette[pair.base].void_surface) return;
    const auto x = rows.x(right);
    const auto base = phase.seed(pair.base, x);
    const auto overlay = mixed ? phase.seed(pair.overlay, x) : StripUV{};
    append_ribbon(geometry, rows, left, right + 1, pair, mixed, base, overlay, true);
}

void append_solid(GroundGeometry& geometry, const StripRows& rows, RowPhase& phase, unsigned first, unsigned end) {
    const unsigned id = rows.current[first].paint.first;
    if (end - first < 2 || rows.slab.surface.palette[id].void_surface) return;
    unsigned visible = first;
    if (!rows.faces_camera(end - 2)) {
        while (visible < end - 2 && !rows.faces_camera(visible)) ++visible;
        if (visible == end - 2) return;
        // G 100b2489..255e keeps at least one quad after the first that faces.
        if (end > visible + 3) {
            do { --end; } while (end > visible + 3 && !rows.faces_camera(end - 2));
        }
    }
    auto uv = phase.seed(id, rows.x(first));
    uv.u = float(uv.u + double(visible - first) * uv.du);
    append_ribbon(geometry, rows, visible, end, {id, id}, false, uv, {});
}

void append_mixed(GroundGeometry& geometry, const StripRows& rows, RowPhase& phase,
                  unsigned first, unsigned end, GroundPair pair) {
    if (end - first < 2) return;
    // G 100b2dcd uses the original length, even when an interior rather
    // than the last quad passed the facing probes.
    auto probe = end - 1;
    do {
        if (rows.faces_camera(--probe)) {
            const auto x = rows.x(first);
            const auto base = phase.seed(pair.base, x);
            const auto overlay = phase.seed(pair.overlay, x);
            append_ribbon(geometry, rows, first, end, pair, true, base, overlay);
            return;
        }
    } while (probe != first);
}

void append_subrow(GroundGeometry& geometry, const StripRows& rows, RowPhase& phase) {
    const unsigned width = rows.current.size();
    unsigned column = 0;
    while (column + 1 < width) {
        const auto paint = rows.current[column].paint;
        if (rows.clips(column) || (!paint.second_weight && rows.previous[column].paint.second_weight)) {
            // G 100b1430/100b37f0: step past the left column, walking quad
            // boundaries until the two clip words at the cursor no longer agree.
            if (rows.shared_clip(column) & rows.shared_clip(column + 1)) {
                ++column;
                continue;
            }
            do {
                append_boundary(geometry, rows, phase, ++column);
            } while (column + 1 < width && rows.shared_clip(column));
            continue;
        }

        const unsigned start = column;
        if (!paint.second_weight) {
            // G 100b2920 tests the next paint samples but the current clips.
            // It never tests the ID of a subsequent solid sample.
            while (column < width && !rows.clips(column)) {
                if (column + 1 < width && (rows.current[column + 1].paint.second_weight ||
                                           rows.previous[column + 1].paint.second_weight)) break;
                ++column;
            }
            if (column == start) ++column;
            else append_solid(geometry, rows, phase, start, column);
        } else {
            const GroundPair pair{paint.first, paint.second};
            // G 100c5070 starts its count at one and inspects the first
            // sample, so the first incompatible sample may be a terminal
            // vertex. The lower-Z row never participates in this bound.
            unsigned limit = column + 1;
            while (limit < width) {
                const auto sample = rows.current[limit - 1].paint;
                if (!sample.second_weight ||
                    !((sample.first == pair.base && sample.second == pair.overlay) ||
                      (sample.first == pair.overlay && sample.second == pair.base))) break;
                ++limit;
            }
            while (column < limit && !rows.clips(column)) ++column;
            append_mixed(geometry, rows, phase, start, column, pair);
        }
        if (column < width) append_boundary(geometry, rows, phase, column);
    }
}
} // namespace

void append_ground_runs(GroundGeometry& geometry, const GroundSlab& slab) {
    if (slab.left >= slab.right || slab.top >= slab.bottom) return;
    const auto [first, end] = trimmed_columns(slab);
    if (end <= first + 1) return;

    const unsigned width = end - first;
    ClipRow a, b;
    auto* previous_clip = &a;
    auto* current_clip = &b;
    const auto set_clip = [&](ClipRow& row, unsigned z) {
        for (unsigned x = 0; x < width; ++x) row[x] = clip_word(slab, first + x, z);
    };
    const auto& grid = slab.grid();
    const float stride = slab.stride();
    RowPhase phase(slab);
    set_clip(*previous_clip, slab.top);
    for (unsigned z = slab.top + 1; z <= slab.bottom; ++z) {
        if (z != slab.top + 1) phase.advance();
        set_clip(*current_clip, z);
        const StripRows rows{slab, first, z, stride,
            std::span(&grid.at(first, z), width), std::span(&grid.at(first, z - 1), width),
            std::span(current_clip->data(), width), std::span(previous_clip->data(), width)};
        append_subrow(geometry, rows, phase);
        std::swap(current_clip, previous_clip);
    }
}
} // namespace boarder
