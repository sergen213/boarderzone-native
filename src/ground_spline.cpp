#include "ground_spline.hpp"
#include "ride_forces.hpp"

#include <algorithm>
#include <cmath>
#include <glm/geometric.hpp>
#include <limits>
#include <stdexcept>
#include <utility>

namespace boarder {
namespace {
// HTL 100054a0 returns the squared norm without a float store.
double distance_squared(glm::vec3 a, glm::vec3 b) {
    const double x = double(a.x) - b.x, z = double(a.z) - b.z;
    return z * z + x * x;
}
} // namespace

GroundSpline::GroundSpline(std::vector<glm::vec3> points) : points_(std::move(points)) {
    // G 1001d419: a one-knot scenery fence has end() == 0, so no panels.
    if (points_.empty()) throw std::runtime_error("Empty ground spline");
}

glm::vec3 GroundSpline::sample(float parameter) const {
    // G 1003fc80 truncates toward zero even for a negative search start.
    // Clamp each knot separately. Rounding all four weights to float would
    // change the short finite difference used to orient the board.
    const int i = int(parameter);
    const int last = int(points_.size()) - 1;
    const auto& a = points_[std::clamp(i, 0, last)];
    const auto& b = points_[std::clamp(i + 1, 0, last)];
    const auto& c = points_[std::clamp(i + 2, 0, last)];
    const auto& d = points_[std::clamp(i + 3, 0, last)];
    const double t = std::max(0., double(parameter) - i), square = t * t;
    const double cube = float(square * t);
    const double w0 = float(1 - 3 * t + 3 * square - cube);
    const double w1 = float(4 - 6 * square + 3 * cube);
    const double w2 = 1 + 3 * (square + t) - 3 * cube;
    const auto axis = [&](int k) {
        return float((w0 * a[k] + w1 * b[k] + w2 * c[k] + cube * d[k]) * (1.f / 6));
    };
    return {axis(0), 0, axis(2)};
}

glm::vec3 GroundSpline::tangent(float parameter) const {
    // G 1003fe50 uses a wider chord on coincident samples, then +X for a
    // collapsed section. This clamp applies to direction only, not position.
    const float u = parameter < 0 ? 0 : std::min(parameter, float(points_.size()) - 3.5f);
    const auto start = sample(u);
    auto delta = sample(u + .01f) - start;
    if (delta == glm::vec3(0)) delta = sample(u + .05f) - start;
    if (delta == glm::vec3(0)) return {1, 0, 0};
    const double scale = ride_inverse_root(float(distance_squared(delta, glm::vec3(0))));
    return {float(delta.x * scale), 0, float(delta.z * scale)};
}

glm::vec3 GroundSpline::normal(float parameter) const {
    // G 1003fe10 / HTL 10002190: preserve the sign of zero on axial sections.
    return glm::cross(tangent(parameter), glm::vec3(0, 1, 0));
}

float GroundSpline::advance(float parameter, float distance) const {
    // G 100400d0 walks chords, not the displacement from the start. Its
    // upper bound is the point count, one beyond the panel loop's end().
    const bool forward = distance > 0;
    const float step = forward ? .005f : -.005f;
    const auto outside = [&](float u) { return forward ? u >= float(points_.size()) : u < 0; };
    if (distance == 0 || outside(parameter)) return 0;
    const float target = std::abs(distance);
    auto previous = sample(parameter);
    float u = parameter, travelled = 0;
    for (;;) {
        const float next = u + step;
        if (next == u) throw std::runtime_error("Ground spline exceeds float stepping range");
        u = next;
        if (outside(u)) break;
        const auto point = sample(u);
        // Round the squared chord before sqrt, but compare the sum before
        // spilling it to the float carried into the next iteration.
        const float square = float(distance_squared(point, previous));
        const double length = travelled + std::sqrt(double(square));
        if (length >= target) break;
        travelled = float(length);
        previous = point;
    }
    return u - parameter;
}

GroundSpline::Projection GroundSpline::closest(glm::vec3 position) const {
    // G 1003faa0 / 10040000: the nearest control point only seeds the
    // search. Accumulate 0.05f; computing the parameter from an integer
    // sample index changes the selected position and tangent.
    int knot = 0;
    float best = std::numeric_limits<float>::max();
    for (int i = 0; i < int(points_.size()); ++i) {
        const double distance = distance_squared(position, points_[i]);
        if (distance < best) {
            best = float(distance);
            knot = i;
        }
    }
    float u = float(knot - 3);
    const auto start = sample(u);
    Projection selected{start, u, distance_squared(position, start)};
    for (double next = double(u) + .05f; next <= knot + 3; next = double(u) + .05f) {
        u = float(next);
        const auto point = sample(u);
        const double distance = distance_squared(position, point);
        // Only the previous best is rounded. Recovery compares the winning
        // point against other curves using its unrounded squared distance.
        if (distance < float(selected.distance_squared)) selected = {point, u, distance};
    }
    return selected;
}
} // namespace boarder
