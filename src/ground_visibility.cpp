#include "ground_visibility.hpp"
#include <algorithm>
#include <cmath>

namespace boarder {
namespace {
constexpr int grid = 8;

// HTL 100054a0, G 100b51d1..5222: only the summed squared distance
// spills to float. Compare against the squared float limit in double
// so equality is retained without rounding the square root to float.
bool exceeds_distance(glm::vec3 anchor, glm::vec3 current, float limit) {
    const double x = double(anchor.x) - current.x;
    const double y = double(anchor.y) - current.y;
    const double z = double(anchor.z) - current.z;
    const float squared = float(z * z + y * y + x * x);
    return squared > double(limit) * limit;
}

// G 100b7040: round to an integer, then clear its low three bits. A
// half-integer immediately below a grid line rounds to the even integer.
float snap_vertex(float value) {
    return float(std::floor((double(value) + .5) / grid) * grid);
}

double turn(glm::vec2 a, glm::vec2 b, glm::vec2 c) {
    return double(b.x - a.x) * (c.y - a.y) - double(b.y - a.y) * (c.x - a.x);
}

double signed_distance(glm::vec2 vertex, glm::vec2 point, glm::vec2 normal) {
    return (double(vertex.x) - point.x) * normal.x + (double(vertex.y) - point.y) * normal.y;
}

// G 100b7ed0. Search along the split line from -400. Both directions of
// a crossing edge are tested: at equality one may advance an extra unit.
glm::vec2 split_crossing(glm::vec2 point, glm::vec2 tangent, glm::vec2 a, glm::vec2 b) {
    const glm::dvec2 edge = glm::dvec2(b) - glm::dvec2(a);
    const glm::dvec2 edge_normal(-edge.y, edge.x);
    const auto side = [&](glm::dvec2 probe) {
        return glm::dot(glm::dvec2(a) - probe, edge_normal) < 0;
    };
    glm::dvec2 probe = glm::dvec2(point) - glm::dvec2(tangent * 400.f);
    const bool start_side = side(probe);
    glm::dvec2 step = glm::dvec2(tangent) * 32.;
    for (int units = 32, attempt = 0; attempt < 400; ++attempt) {
        probe += step;
        if (side(probe) == start_side) continue;
        if (units == 1) break;
        probe -= step;
        step *= .5;
        units /= 2;
    }
    return glm::vec2(probe);
}

// G 100b7b23..8b, 100b7ba0. Spill the blended X to float before snapping.
// Subtracting 0.5 and rounding to even changes the integer threshold at
// exact ties, retaining each multiple of eight and no X just below it.
int row_x(glm::vec2 a, glm::vec2 b, int z) {
    const double t = (double(z) - a.y) / (double(b.y) - a.y);
    const float x = float(double(a.x) * (1 - t) + double(b.x) * t);
    return int(std::max(0.f, x)) / grid * grid;
}
} // namespace

void GroundVisibility::Polygon::add(glm::vec2 point) {
    vertices[count++] = {snap_vertex(point.x), snap_vertex(point.y)};
}

// G 100b77d0, 100b71e0, 100b6ff0. Points on the line count on the
// same side as smaller Z (smaller X for a vertical edge).
bool GroundVisibility::Polygon::supports_edge(unsigned a, unsigned b) const {
    const auto start = vertices[a], end = vertices[b];
    const bool vertical = start.x == end.x;
    const double slope = vertical ? 0 : double(start.y - end.y) / (start.x - end.x);
    const float intercept = float(end.y - slope * end.x);
    unsigned below = 0;
    for (unsigned i = 0; i < count; ++i) {
        if (i == a || i == b) continue;
        const auto p = vertices[i];
        if (vertical ? p.x <= start.x : p.y <= double(float(slope)) * p.x + intercept) ++below;
    }
    return below == 0 || below == count - 2;
}

bool GroundVisibility::Polygon::straight_vertex(unsigned index) const {
    // G 100b75b0 tests two supporting edges before removing a vertex.
    // With |sin(angle)| < .01 the squared unit-vector sum is <= 1
    // exactly on the obtuse branch. Avoid normalizing every candidate.
    constexpr double tolerance = .01f;
    const auto point = vertices[index];
    for (unsigned a = 0; a < count; ++a) {
        if (a == index) continue;
        const auto u = vertices[a] - point;
        for (unsigned b = a + 1; b < count; ++b) {
            if (b == index) continue;
            const auto v = vertices[b] - point;
            const double dot = double(u.x) * v.x + double(u.y) * v.y;
            if (dot >= 0) continue;
            const double cross = turn(point, vertices[a], vertices[b]);
            if (cross * cross >= tolerance * tolerance * (dot * dot + cross * cross)) continue;
            if (supports_edge(index, a) && supports_edge(index, b)) return true;
        }
    }
    return false;
}

// G 100b73b0, 100b7150: keep the boundary edges, not a quadrilateral
// through the four far corners. Rebuild after each cut since snapping can
// collapse vertices or move an intersection off its source edge.
void GroundVisibility::Polygon::hull() {
    // G 100b7540, 100b75b0: filter the snapped points before discarding
    // interior vertices. Removing a shallow corner can expose another one.
    for (unsigned i = 0; i < count; ++i) {
        for (unsigned j = i + 1; j < count;) {
            if (vertices[j] == vertices[i]) vertices[j] = vertices[--count];
            else ++j;
        }
    }
    for (unsigned i = 0; i < count && count >= 3;) {
        if (straight_vertex(i)) vertices[i] = vertices[--count];
        else ++i;
    }
    if (count < 3) return;
    // At most fourteen points. Insert the indices in order without
    // disturbing equal-key points in the input used to seed the scan.
    const auto insert = [&](auto& order, unsigned size, unsigned index, auto precedes) {
        while (size && precedes(vertices[index], vertices[order[size - 1]])) {
            order[size] = order[size - 1];
            --size;
        }
        order[size] = index;
    };
    std::array<unsigned, capacity> by_x;
    for (unsigned i = 0; i < count; ++i)
        insert(by_x, i, i, [](auto a, auto b) {
            return a.x < b.x || (a.x == b.x && a.y < b.y);
        });
    std::array<unsigned, 2 * capacity> boundary;
    unsigned size = 0;
    for (bool reverse : {false, true}) {
        const unsigned start = size;
        for (unsigned i = 0; i < count; ++i) {
            const auto next = by_x[reverse ? count - 1 - i : i];
            while (size >= start + 2 &&
                   turn(vertices[boundary[size - 2]], vertices[boundary[size - 1]], vertices[next]) <= 0) {
                --size;
            }
            boundary[size++] = next;
        }
        --size; // The other chain includes this endpoint.
    }
    if (size < 3) return;

    unsigned on_boundary = 0;
    for (unsigned i = 0; i < size; ++i) {
        const unsigned index = boundary[i];
        neighbors[index] = {boundary[i == 0 ? size - 1 : i - 1], boundary[i + 1 == size ? 0 : i + 1]};
        on_boundary |= 1u << index;
    }
    // G 100b73b0, 100b8040. Equal-Z keys retain their order after
    // simplification. In particular the seed isn't the leftmost minimum.
    for (unsigned i = 0; i < count; ++i) {
        if (!(on_boundary & (1u << i))) continue;
        insert(by_row, boundary_count++, i, [](auto a, auto b) { return a.y < b.y; });
    }
}

void GroundVisibility::Polygon::split(glm::vec2 point, glm::vec2 normal,
                                      Polygon& front, Polygon& back) const {
    std::array<bool, capacity> in_front;
    for (unsigned i = 0; i < boundary_count; ++i) {
        const unsigned index = by_row[i];
        in_front[index] = signed_distance(vertices[index], point, normal) < 0;
        (in_front[index] ? front : back).add(vertices[index]);
    }
    const glm::vec2 tangent(-normal.y, normal.x);
    // G 100b7c40: carry existing vertices first, then append directed
    // edge crossings to both outputs, in source Z order.
    for (unsigned i = 0; i < boundary_count; ++i) {
        const unsigned a = by_row[i];
        for (unsigned j = 0; j < boundary_count; ++j) {
            const unsigned b = by_row[j];
            if ((neighbors[a].previous != b && neighbors[a].next != b) || in_front[a] == in_front[b]) {
                continue;
            }
            const auto hit = split_crossing(point, tangent, vertices[a], vertices[b]);
            front.add(hit);
            back.add(hit);
        }
    }
    front.hull();
    back.hull();
}

void GroundVisibility::Polygon::scan(std::vector<GroundSpan>& rows) const {
    if (boundary_count == 0) return;
    const unsigned seed = by_row[0];
    const auto origin = vertices[seed];
    const int last_z = int(vertices[by_row[boundary_count - 1]].y);
    const int seed_x = int(std::max(0.f, origin.x));
    // G 100b78d0, 100af629: the initial point is collected before either
    // edge walks. Preserve it even though it does not cover any cells.
    int z = int(origin.y);
    rows.push_back({z, seed_x, seed_x});

    const auto previous = vertices[neighbors[seed].previous] - origin;
    const auto next = vertices[neighbors[seed].next] - origin;
    const bool left_walks_forward = double(next.x) * previous.y < double(previous.x) * next.y;
    struct Edge { unsigned start, end; };
    const auto step = [&](Edge& edge, bool forwards) {
        if (z > vertices[edge.end].y) {
            edge.start = edge.end;
            edge.end = forwards ? neighbors[edge.start].next : neighbors[edge.start].previous;
        }
        return row_x(vertices[edge.start], vertices[edge.end], z);
    };
    Edge left{seed, left_walks_forward ? neighbors[seed].next : neighbors[seed].previous};
    Edge right{seed, left_walks_forward ? neighbors[seed].previous : neighbors[seed].next};
    // A convex hull above its lowest row has two rising edges. An edge
    // ending on this row is still active; include the final row as well.
    while (z < last_z) {
        z += grid;
        rows.push_back({z, step(left, left_walks_forward), step(right, !left_walks_forward)});
    }
}

GroundVisibility::GroundVisibility(float width, GroundDetail detail, glm::vec3 eye,
                                   const glm::mat4& view, const glm::mat4& projection) {
    if (detail.quality == 1) submission_order_ = {1, 2, 0};

    // Convert the native right/up/back view rows to the course's X/Z
    // projection of right/down/forward, including roll.
    const glm::vec2 center(eye.x, eye.z);
    const glm::vec2 right(view[0][0], view[2][0]), down(-view[0][1], -view[2][1]);
    const glm::vec2 forward(-view[0][2], -view[2][2]);
    if (forward == glm::vec2(0)) return; // G 100b5467: no horizontal heading.
    const glm::dvec2 heading(forward);
    const glm::vec2 normal(heading / std::sqrt(glm::dot(heading, heading)));
    const glm::vec2 tangent(-normal.y, normal.x);
    const float x = 1 / projection[0][0], y = 1 / projection[1][1];
    const float distance = width * .5f * 1.5733334f;
    // Expanding the lens horizontally must not pull the forward edge of
    // the snow toward the rider. Retain the stock 4:3 reach, but project
    // the sides through the actual window corners below.
    const float depth_x = std::min(x, y * (4.f / 3.f));
    const float scale = distance / std::sqrt(depth_x * depth_x + y * y + 1);
    Polygon footprint;
    auto& projected = detail.quality == 4 ? bands_[0] : footprint;
    // G 100d3056 (EU 100d2fb6), 100b5123, 100b56a6: normalized 3D
    // corner rays first, then the four transformed near offsets.
    for (float sy : {-1.f, 1.f}) {
        for (float sx : {-1.f, 1.f}) {
            projected.add(center + (forward + right * (sx * x) + down * (sy * y)) * scale);
        }
    }
    constexpr float near_extent = 16;
    for (float sy : {1.f, -1.f}) {
        for (float sx : {1.f, -1.f}) {
            const auto offset = (normal * sx + tangent * sy) * near_extent;
            projected.add(center + right * offset.x + forward * offset.y);
        }
    }
    projected.hull();
    if (detail.quality == 4) return;
    Polygon remaining;
    footprint.split(center + forward * detail.middle, normal, bands_[0], remaining);
    remaining.split(center + forward * detail.far, normal, bands_[1], bands_[2]);
}

void GroundVisibility::scan(std::array<GroundBand, 3>& bands) const {
    for (unsigned i = 0; i < bands.size(); ++i) {
        auto& band = bands[i];
        band.level = submission_order_[i];
        band.rows.clear();
        bands_[band.level].scan(band.rows);
    }
}

const GroundVisibility& GroundVisibilityCache::update(float width, GroundDetail detail, glm::vec3 eye,
                                                      const glm::mat4& view, const glm::mat4& projection) {
    // G 100b5224..5298: both anchors advance together. Roll affects
    // the footprint but does not by itself trigger a new scan definition.
    const glm::vec3 forward(-view[0][2], -view[1][2], -view[2][2]);
    if (!visibility_ || exceeds_distance(eye_, eye, 8.f) || exceeds_distance(forward_, forward, .15f)) {
        visibility_.emplace(width, detail, eye, view, projection);
        eye_ = eye;
        forward_ = forward;
    }
    return *visibility_;
}
} // namespace boarder
