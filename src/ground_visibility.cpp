#include "ground_visibility.hpp"
#include <algorithm>
#include <cmath>

namespace boarder {
namespace {
constexpr float grid = 8;

// G 100b7040: round to an integer, then clear its low three bits. A
// half-integer immediately below a grid line rounds to the even integer.
float snap_vertex(float value) {
    return float(std::floor((double(value) + .5) / grid) * grid);
}

double turn(glm::vec2 a, glm::vec2 b, glm::vec2 c) {
    return double(b.x - a.x) * (c.y - a.y) - double(b.y - a.y) * (c.x - a.x);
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
    auto begin = vertices.begin(), end = begin + count;
    std::sort(begin, end, [](glm::vec2 a, glm::vec2 b) {
        return a.x < b.x || (a.x == b.x && a.y < b.y);
    });
    right_edge = vertices[count - 1].x;
    std::array<glm::vec2, 2 * capacity> boundary;
    unsigned size = 0;
    for (bool reverse : {false, true}) {
        const unsigned start = size;
        for (unsigned i = 0; i < count; ++i) {
            const auto next = vertices[reverse ? count - 1 - i : i];
            while (size >= start + 2 && turn(boundary[size - 2], boundary[size - 1], next) <= 0) --size;
            boundary[size++] = next;
        }
        --size; // The other chain includes this endpoint.
    }
    count = size;
    std::copy_n(boundary.begin(), size, begin);
    first_row = last_row = vertices[0].y;
    for (unsigned i = 1; i < count; ++i) {
        first_row = std::min(first_row, vertices[i].y);
        last_row = std::max(last_row, vertices[i].y);
    }
}

void GroundVisibility::Polygon::split(glm::vec2 point, glm::vec2 normal,
                                      Polygon& front, Polygon* back) const {
    if (count < 3) return;
    const glm::vec2 tangent(-normal.y, normal.x);
    auto a = vertices[count - 1];
    float from = glm::dot(a - point, normal);
    for (unsigned i = 0; i < count; ++i) {
        const auto b = vertices[i];
        const float to = glm::dot(b - point, normal);
        if (to < 0) front.add(b);
        else if (back) back->add(b);
        if ((from < 0) != (to < 0)) {
            // G 100b7c40, 100b7ed0: both polygons receive the crossing.
            // The original searches along the split tangent from -400 in
            // steps of 32 down to 1. Solve for the terminal unit step; the
            // two edge directions differ only at an exact integer crossing.
            const auto hit = a + (b - a) * (from / (from - to));
            const float distance = glm::dot(hit - point, tangent);
            const auto insert = [&](float step) {
                const auto intersection = point + tangent * step;
                front.add(intersection);
                if (back) back->add(intersection);
            };
            insert(std::ceil(distance));
            if (distance == std::floor(distance)) insert(distance + 1);
        }
        a = b;
        from = to;
    }
    front.hull();
    if (back) back->hull();
}

bool GroundVisibility::Polygon::overlaps(glm::vec2 low, glm::vec2 high, unsigned stride) const {
    if (count < 3 || high.x <= vertices[0].x || low.x >= right_edge ||
        high.y <= first_row + grid || low.y >= last_row + grid) return false;
    // G 100b78d0 initializes both ends at a single point. Subsequent
    // rows advance eight units, through the last vertex inclusive. Only
    // evaluate the handful of strips that could touch this chunk.
    const float start = std::max(first_row + grid, std::floor(low.y / grid) * grid);
    for (double row = start; row <= last_row && row < high.y; row += grid) {
        const float z = float(row);
        float left = std::max(0.f, right_edge), right = 0;
        auto a = vertices[count - 1];
        for (unsigned i = 0; i < count; ++i) {
            const auto b = vertices[i];
            if (a.y != b.y && z >= std::min(a.y, b.y) && z <= std::max(a.y, b.y)) {
                const float x = a.x + (b.x - a.x) * ((z - a.y) / (b.y - a.y));
                // G 100b7ba0 snaps both endpoints down, unlike vertices.
                const float edge = std::max(0.f, std::floor(x / grid) * grid);
                left = std::min(left, edge);
                right = std::max(right, edge);
            }
            a = b;
        }
        // G 100b0f7f..0fab: count both endpoints of the entire row,
        // not just the span touching this chunk. Rejected rows still advance.
        if (right - left > 399 * stride) continue;
        if (left < right && left < high.x && right > low.x) return true;
    }
    return false;
}

GroundVisibility::GroundVisibility(float width, GroundDetail detail, glm::vec3 eye,
                                   const glm::mat4& view, const glm::mat4& projection)
    : eye_(eye.x, eye.z) {
    constexpr float diagonal = 1.41421356f, near_extent = 16;
    const float distance = width * .5f * 1.5733334f;
    const float reach = std::max(distance, near_extent * diagonal) + grid * diagonal;
    limit_squared_ = reach * reach;
    if (detail.levels == 1) return;

    // Convert the native right/up/back view rows to the course's X/Z
    // projection of right/down/forward. Use this frame, including roll,
    // rather than carrying the original's stale camera across replay seeks.
    const glm::vec2 right(view[0][0], view[2][0]), down(-view[0][1], -view[2][1]);
    const glm::vec2 forward(-view[0][2], -view[2][2]);
    const float horizontal = glm::dot(forward, forward);
    if (horizontal == 0) return;
    outer_level_ = 2;
    const auto normal = forward / std::sqrt(horizontal);
    const glm::vec2 tangent(-normal.y, normal.x);
    const float x = 1 / projection[0][0], y = 1 / projection[1][1];
    const float scale = distance / std::sqrt(x * x + y * y + 1);
    Polygon footprint;
    for (float sx : {-1.f, 1.f}) {
        for (float sy : {-1.f, 1.f}) {
            // G 100d3056 (EU 100d2fb6), 100b5123: normalize in 3D before
            // projecting. The four near offsets also pass through the
            // camera matrix, in the same loop as the rays (100b56a6).
            footprint.add(eye_ + (forward + right * (sx * x) + down * (sy * y)) * scale);
            const auto offset = (normal * sx + tangent * sy) * near_extent;
            footprint.add(eye_ + right * offset.x + forward * offset.y);
        }
    }
    footprint.hull();
    Polygon remaining;
    footprint.split(eye_ + forward * detail.middle, normal, bands_[0], &remaining);
    remaining.split(eye_ + forward * detail.far, normal, bands_[1], nullptr);
}

std::optional<unsigned> GroundVisibility::select(glm::vec3 center, glm::vec2 half_span) const {
    const glm::vec2 position(center.x, center.z);
    const float x = std::max(0.f, std::abs(position.x - eye_.x) - half_span.x);
    const float z = std::max(0.f, std::abs(position.y - eye_.y) - half_span.y);
    if (x * x + z * z > limit_squared_) return std::nullopt;
    for (unsigned level = 0; level < outer_level_; ++level)
        if (bands_[level].overlaps(position - half_span, position + half_span, 2u << level)) return level;
    // Do not punch holes at the edge of the original scan, especially on
    // wide displays. Keep the radial safety margin at the outermost LOD.
    return outer_level_;
}
} // namespace boarder
