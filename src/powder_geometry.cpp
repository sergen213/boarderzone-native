#include "powder_geometry.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace boarder {
namespace {
using hr::render::Vertex;
using Point = std::array<float, 2>;
using Edge = std::array<Point, 2>;
using Triangle = std::array<Point, 3>;
using Corners = std::array<const Vertex*, 3>;
using Indices = std::array<std::uint32_t, 3>;
using Weights = std::array<unsigned, 3>;

constexpr float feather = .25f;
constexpr unsigned max_divisions = 64;

Point project(glm::vec3 p) { return {p.x, p.z}; }
glm::vec2 vector(Point p) { return {p[0], p[1]}; }
float cross(glm::vec2 a, glm::vec2 b) { return a.x * b.y - a.y * b.x; }

Triangle footprint(const Corners& corners) {
    return {project(corners[0]->position), project(corners[1]->position), project(corners[2]->position)};
}

Edge edge(const Triangle& triangle, unsigned opposite) {
    const Point a = triangle[(opposite + 1) % 3], b = triangle[(opposite + 2) % 3];
    return a < b ? Edge{a, b} : Edge{b, a};
}

bool overlaps(const Triangle& t, glm::vec4 bounds) {
    return std::min({t[0][0], t[1][0], t[2][0]}) < bounds.z &&
           std::max({t[0][0], t[1][0], t[2][0]}) > bounds.x &&
           std::min({t[0][1], t[1][1], t[2][1]}) < bounds.w &&
           std::max({t[0][1], t[1][1], t[2][1]}) > bounds.y;
}

Corners corners_of(std::span<const Vertex> vertices, const Indices& triangle) {
    return {&vertices[triangle[0]], &vertices[triangle[1]], &vertices[triangle[2]]};
}

// Use the same integer barycentric weights on both passes, including on edges
// whose two incident triangles order their endpoints in opposite directions.
Vertex interpolate(const Corners& corners, const Weights& w, unsigned n) {
    const auto blend = [&]<glm::length_t Length>(glm::vec<Length, float> Vertex::*member) {
        using Wide = glm::vec<Length, double>;
        return glm::vec<Length, float>((Wide(corners[0]->*member) * double(w[0]) +
                                        Wide(corners[1]->*member) * double(w[1]) +
                                        Wide(corners[2]->*member) * double(w[2])) / double(n));
    };
    std::uint32_t color = 0;
    for (unsigned shift = 0; shift < 32; shift += 8) {
        const auto channel = [shift](const Vertex* v) { return v->color >> shift & 255; };
        color |= ((channel(corners[0]) * w[0] + channel(corners[1]) * w[1] + channel(corners[2]) * w[2] +
                   n / 2) / n) << shift;
    }
    return {blend(&Vertex::position), blend(&Vertex::normal), blend(&Vertex::uv0), blend(&Vertex::uv1), color};
}

struct Seam {
    Triangle points;
    std::array<bool, 3> pinned_corner{};
    std::array<float, 3> altitude{}; // Zero opposite a shared edge, otherwise XZ distance to the locked side.

    float gate(glm::vec2 position, const Weights& w, unsigned n) const {
        const bool on_edge = !w[0] || !w[1] || !w[2];
        float weight = 1;
        for (unsigned i = 0; i < 3; ++i) {
            if (pinned_corner[i] && (!on_edge || w[i])) {
                const auto delta = position - vector(points[i]);
                weight = std::min(weight, glm::dot(delta, delta) / (feather * feather));
            }
            // At shared edges only the two endpoints may influence the gate,
            // so the other face computes exactly the same height there.
            if (!on_edge && altitude[i] > 0)
                weight = std::min(weight, (altitude[i] / feather) * (float(w[i]) / float(n)));
        }
        return weight;
    }
};

void subdivide(PowderGeometry& output, const Corners& corners, const Indices& source, const Seam& seam, unsigned n) {
    std::array<std::uint32_t, (max_divisions + 1) * (max_divisions + 2) / 2> grid;
    const auto at = [n](unsigned b, unsigned c) { return b * (2 * n + 3 - b) / 2 + c; };
    for (unsigned b = 0; b <= n; ++b) {
        for (unsigned c = 0; c <= n - b; ++c) {
            const Weights w{n - b - c, b, c};
            auto& index = grid[at(b, c)];
            const auto nearest = unsigned(std::max_element(w.begin(), w.end()) - w.begin());
            if (w[nearest] == n) {
                index = source[nearest];
                output.vertices[index].uv1.x = seam.pinned_corner[nearest] ? 0.f : 1.f;
                continue;
            }
            if ((!w[0] && seam.altitude[0] > 0) || (!w[1] && seam.altitude[1] > 0) || (!w[2] && seam.altitude[2] > 0)) {
                // Collapse a locked edge onto its original endpoints, then drop
                // the degenerate slivers. The coarse neighbor has no T-junction.
                index = source[nearest];
                continue;
            }
            index = std::uint32_t(output.vertices.size());
            auto vertex = interpolate(corners, w, n);
            vertex.uv1.x = seam.gate({vertex.position.x, vertex.position.z}, w, n);
            output.vertices.push_back(vertex);
        }
    }
    const auto emit = [&](unsigned a, unsigned b, unsigned c) {
        if (grid[a] != grid[b] && grid[b] != grid[c] && grid[c] != grid[a])
            output.indices.insert(output.indices.end(), {grid[a], grid[b], grid[c]});
    };
    for (unsigned b = 0; b < n; ++b) {
        for (unsigned c = 0; c < n - b; ++c) {
            const unsigned a = at(b, c), right = at(b + 1, c);
            emit(a, right, a + 1);
            if (c + 1 < n - b) emit(right, right + 1, a + 1);
        }
    }
}
} // namespace

PowderPatch powder_patch(unsigned ground_level, float stride, glm::vec4 dirty, glm::vec4 window) {
    if (ground_level != 0 || !(window.z > 0.f)) return {};
    const glm::vec2 origin(window);
    const auto low = glm::max(glm::vec2(dirty), origin);
    const auto high = glm::min(glm::vec2(dirty.z, dirty.w), origin + 1.f / window.z);
    if (!(high.x > low.x && high.y > low.y)) return {};
    // Leave a collar beyond the live samples, and quantize to whole ground
    // cells so small pressure-field motion does not rebuild the mesh.
    const auto minimum = glm::floor((low - feather) / stride) * stride;
    const auto maximum = glm::ceil((high + feather) / stride) * stride;
    // The near strip's diagonal is sqrt(2) times a lattice interval.
    const auto divisions = unsigned(std::clamp(std::ceil(stride * (1.41421356f / .125f)), 1.f, float(max_divisions)));
    return {{minimum.x, minimum.y, maximum.x, maximum.y}, divisions};
}

float PowderGeometry::displacement_weight(glm::vec2 xz) const {
    // Binary-search the first original face that reaches this X. The local
    // triangle search is confined to the original cells covering this point.
    auto face = std::ranges::lower_bound(faces_, xz.x, {}, &Footprint::prefix_right);
    const auto signed_area = [](glm::dvec2 a, glm::dvec2 b) { return a.x * b.y - a.y * b.x; };
    const auto point = glm::dvec2(xz);
    for (; face != faces_.end() && face->bounds.x <= xz.x; ++face) {
        if (xz.x > face->bounds.z || xz.y < face->bounds.y || xz.y > face->bounds.w) continue;
        const auto relative = [&](const Vertex& v) { return glm::dvec2(v.position.x, v.position.z) - point; };
        for (auto i = face->index_first; i < face->index_end; i += 3) {
            const auto& a = vertices[indices[i]];
            const auto& b = vertices[indices[i + 1]];
            const auto& c = vertices[indices[i + 2]];
            const auto u = relative(a), v = relative(b), w = relative(c);
            const double wa = signed_area(v, w), wb = signed_area(w, u), wc = signed_area(u, v);
            if (std::min({wa, wb, wc}) < 0 && std::max({wa, wb, wc}) > 0) continue;
            const double sum = wa + wb + wc;
            if (sum == 0) continue;
            return std::clamp(float((wa * a.uv1.x + wb * b.uv1.x + wc * c.uv1.x) / sum), 0.f, 1.f);
        }
    }
    return 0;
}

bool PowderGeometry::refine(std::span<const Vertex> source_vertices, std::span<const std::uint32_t> source_indices,
                            const GroundDrawRanges& source_ranges, const PowderPatch& patch, unsigned powder_materials) {
    faces_.clear();
    if (!patch.divisions || !powder_materials) return false;
    const unsigned powder_passes = powder_materials | (powder_materials << 16);
    const auto read_triangle = [&](std::uint32_t first) {
        return Indices{source_indices[first], source_indices[first + 1], source_indices[first + 2]};
    };
    struct Face { unsigned passes = 0; bool recorded = false; };
    struct Candidate { std::uint32_t first; Face* face; };
    std::map<Triangle, Face> faces;
    std::vector<Candidate> candidates;
    for (unsigned pass = 0; pass < source_ranges.size(); ++pass) {
        const auto [first, count] = source_ranges[pass];
        for (auto at = first; at < first + count; at += 3) {
            auto triangle = footprint(corners_of(source_vertices, read_triangle(at)));
            if (!overlaps(triangle, patch.bounds)) continue;
            const auto a = vector(triangle[0]), b = vector(triangle[1]), c = vector(triangle[2]);
            // Vertical LOD seams carry their authored triangles unchanged.
            if (cross(b - a, c - a) == 0.f) continue;
            std::ranges::sort(triangle);
            auto& face = faces[triangle];
            face.passes |= 1u << pass;
            if (powder_passes & (1u << pass)) candidates.push_back({at, &face});
        }
    }
    // Coincident triangles are the original base/paint overlay. Mixed paint
    // touching a non-powder or void layer stays fixed; both powder passes move
    // together, and each keeps its own interpolated baked light and paint.
    std::erase_if(candidates, [&](const Candidate& part) { return part.face->passes & ~powder_passes; });
    if (candidates.empty()) return false;
    std::map<Edge, unsigned> edges;
    std::size_t eligible_faces = 0;
    for (const auto& [triangle, face] : faces) {
        if (face.passes & ~powder_passes) continue;
        ++eligible_faces;
        for (unsigned i = 0; i < 3; ++i) ++edges[edge(triangle, i)];
    }
    std::set<Point> pinned;
    for (const auto& [side, count] : edges) {
        if (count != 2) pinned.insert(side.begin(), side.end());
    }

    const unsigned n = patch.divisions;
    const auto samples_per_face = (n + 1) * (n + 2) / 2;
    faces_.reserve(eligible_faces);
    vertices.reserve(source_vertices.size() + candidates.size() * (samples_per_face - 3));
    vertices.assign(source_vertices.begin(), source_vertices.end());
    indices.clear();
    indices.reserve(source_indices.size() + candidates.size() * 3 * (n * n - 1));
    auto candidate = candidates.begin();
    for (unsigned pass = 0; pass < source_ranges.size(); ++pass) {
        const auto [first, count] = source_ranges[pass];
        const auto draw_first = std::uint32_t(indices.size());
        auto at = first;
        for (; candidate != candidates.end() && candidate->first < first + count; ++candidate) {
            indices.insert(indices.end(), source_indices.begin() + at, source_indices.begin() + candidate->first);
            at = candidate->first + 3;
            const auto triangle = read_triangle(candidate->first);
            const auto corners = corners_of(source_vertices, triangle);
            Seam seam{footprint(corners)};
            for (unsigned i = 0; i < 3; ++i) {
                seam.pinned_corner[i] = pinned.contains(seam.points[i]);
                const auto side = edge(seam.points, i);
                if (edges.at(side) == 2) continue;
                const auto delta = vector(side[1]) - vector(side[0]);
                seam.altitude[i] = std::abs(cross(delta, vector(seam.points[i]) - vector(side[0]))) / glm::length(delta);
            }
            const auto first_new_index = std::uint32_t(indices.size());
            subdivide(*this, corners, triangle, seam, n);
            if (!candidate->face->recorded) {
                const auto a = vector(seam.points[0]), b = vector(seam.points[1]), c = vector(seam.points[2]);
                const auto low = glm::min(a, glm::min(b, c)), high = glm::max(a, glm::max(b, c));
                faces_.push_back({{low, high}, high.x, first_new_index, std::uint32_t(indices.size())});
                candidate->face->recorded = true;
            }
        }
        indices.insert(indices.end(), source_indices.begin() + at, source_indices.begin() + first + count);
        ranges[pass] = {draw_first, std::uint32_t(indices.size() - draw_first)};
    }
    std::ranges::sort(faces_, {}, [](const Footprint& face) { return face.bounds.x; });
    float right = faces_.front().bounds.z;
    for (auto& face : faces_) face.prefix_right = right = std::max(right, face.bounds.z);
    return true;
}
} // namespace boarder
