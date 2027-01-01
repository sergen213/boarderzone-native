#include "powder_geometry.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <set>
#include <utility>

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
    std::array<float, 3> coverage{1.f, 1.f, 1.f};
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

std::uint64_t hash_words(const void* data, std::size_t size) {
    std::uint64_t hash = 1469598103934665603ull;
    for (std::size_t at = 0; at < size; at += 4) {
        std::uint32_t word;
        std::memcpy(&word, static_cast<const std::byte*>(data) + at, sizeof word);
        hash = (hash ^ word) * 1099511628211ull;
    }
    return hash;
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

const PowderGeometry::Subdivision& PowderGeometry::subdivision(const FaceKey& key) {
    static_assert(sizeof(FaceKey) == 3 * sizeof(Vertex) + 10 * 4); // No padding to compare or hash.
    auto& part = cache_[hash_words(&key, sizeof key)];
    const bool cached = part.used && std::memcmp(&part.key, &key, sizeof key) == 0;
    part.used = refined_;
    if (cached) return part;
    part.key = key;
    part.serial = ++serials_;
    part.vertices.clear();
    part.indices.clear();
    part.strips.clear();

    const unsigned n = key.divisions;
    const Corners corners{&key.corners[0], &key.corners[1], &key.corners[2]};
    Seam seam{footprint(corners)};
    for (unsigned i = 0; i < 3; ++i) {
        seam.coverage[i] = key.coverage[i];
        seam.altitude[i] = key.altitude[i];
        seam.pinned_corner[i] = key.pinned[i];
    }
    const bool weighted = seam.coverage != std::array{1.f, 1.f, 1.f};
    std::array<std::uint32_t, (max_divisions + 1) * (max_divisions + 2) / 2> grid;
    const auto at = [n](unsigned b, unsigned c) { return b * (2 * n + 3 - b) / 2 + c; };
    for (unsigned b = 0; b <= n; ++b) {
        for (unsigned c = 0; c <= n - b; ++c) {
            const Weights w{n - b - c, b, c};
            auto& index = grid[at(b, c)];
            const auto nearest = unsigned(std::max_element(w.begin(), w.end()) - w.begin());
            // A corner itself, or a sample of a locked edge: collapse the latter
            // onto its original endpoints, then drop the degenerate slivers.
            // The coarse neighbor has no T-junction.
            if (w[nearest] == n || (!w[0] && seam.altitude[0] > 0) || (!w[1] && seam.altitude[1] > 0) ||
                (!w[2] && seam.altitude[2] > 0)) {
                index = nearest;
                continue;
            }
            index = std::uint32_t(3 + part.vertices.size());
            auto vertex = interpolate(corners, w, n);
            vertex.uv1.x = seam.gate({vertex.position.x, vertex.position.z}, w, n);
            if (weighted) {
                const auto& p = seam.coverage;
                // Use the same interpolation on both copies of a shared edge.
                vertex.uv1.x *= float((double(p[0]) * w[0] + double(p[1]) * w[1] + double(p[2]) * w[2]) / n);
            }
            part.vertices.push_back(vertex);
        }
    }
    const auto emit = [&](unsigned a, unsigned b, unsigned c) {
        if (grid[a] != grid[b] && grid[b] != grid[c] && grid[c] != grid[a])
            part.indices.insert(part.indices.end(), {grid[a], grid[b], grid[c]});
    };
    const auto row_bounds = [&](unsigned b) {
        constexpr float infinity = std::numeric_limits<float>::infinity();
        glm::vec2 low(infinity), high(-infinity);
        for (unsigned c = 0, i = at(b, 0); c <= n - b; ++c) {
            const auto index = grid[i + c];
            const auto& p = index < 3 ? key.corners[index].position : part.vertices[index - 3].position;
            const glm::vec2 xz(p.x, p.z);
            low = glm::min(low, xz);
            high = glm::max(high, xz);
        }
        return glm::vec4(low, high);
    };
    auto row = row_bounds(0);
    for (unsigned b = 0; b < n; ++b) {
        for (unsigned c = 0; c < n - b; ++c) {
            const unsigned a = at(b, c), right = at(b + 1, c);
            emit(a, right, a + 1);
            if (c + 1 < n - b) emit(right, right + 1, a + 1);
        }
        // Bound the emitted strip by its two actual lattice rows, including
        // endpoints used to collapse locked edges. Keep draw order at seams.
        const auto next = row_bounds(b + 1);
        part.strips.push_back({glm::vec4(glm::min(glm::vec2(row), glm::vec2(next)),
                                         glm::max(glm::vec2(row.z, row.w), glm::vec2(next.z, next.w))),
                               std::uint32_t(part.indices.size())});
        row = next;
    }
    return part;
}

float PowderGeometry::displacement_weight(glm::vec2 xz) const {
    // Binary-search the first original face that reaches this X. The local
    // triangle search is confined to the original cells covering this point.
    auto face = std::ranges::lower_bound(faces_, xz.x, {}, &Footprint::prefix_right);
    const auto signed_area = [](glm::dvec2 a, glm::dvec2 b) { return a.x * b.y - a.y * b.x; };
    const auto point = glm::dvec2(xz);
    const auto relative = [&](const Vertex& v) { return glm::dvec2(v.position.x, v.position.z) - point; };
    for (; face != faces_.end() && face->bounds.x <= xz.x; ++face) {
        if (xz.x > face->bounds.z || xz.y < face->bounds.y || xz.y > face->bounds.w) continue;
        auto first = face->index_first;
        for (auto s = face->strip_first; s < face->strip_end; ++s) {
            const auto& strip = strips_[s];
            auto i = std::exchange(first, strip.index_end);
            const auto bounds = strip.bounds;
            if (xz.x < bounds.x || xz.x > bounds.z || xz.y < bounds.y || xz.y > bounds.w) continue;
            for (; i < strip.index_end; i += 3) {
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
    }
    return 0;
}

bool PowderGeometry::refine(std::span<const Vertex> source_vertices, std::span<const std::uint32_t> source_indices,
                            const GroundDrawRanges& source_ranges, const PowderPatch& patch, unsigned powder_materials) {
    ++revision_;
    faces_.clear();
    strips_.clear();
    displaced_passes_ = 0;
    ++refined_;
    if (!patch.divisions || !powder_materials) return false;
    const unsigned powder_passes = powder_materials | (powder_materials << 16);
    const auto read_triangle = [&](std::uint32_t first) {
        return Indices{source_indices[first], source_indices[first + 1], source_indices[first + 2]};
    };
    struct Face {
        unsigned passes = 0;
        std::array<float, 3> snow{};
        bool moving = false, recorded = false;
    };
    struct EdgeUse {
        unsigned moving = 0;
        bool transition = false;
        bool shared() const { return moving == 2 && !transition; }
    };
    struct Candidate { std::uint32_t first; Face* face; };
    std::map<Triangle, Face> faces;
    std::map<Edge, EdgeUse> edges;
    std::vector<Candidate> candidates;
    for (unsigned pass = 0; pass < source_ranges.size(); ++pass) {
        const auto [first, count] = source_ranges[pass];
        const unsigned bit = 1u << pass;
        for (auto at = first; at < first + count; at += 3) {
            const auto corners = corners_of(source_vertices, read_triangle(at));
            const auto points = footprint(corners);
            if (!overlaps(points, patch.bounds)) continue;
            const auto a = vector(points[0]), b = vector(points[1]), c = vector(points[2]);
            if (cross(b - a, c - a) == 0.f) {
                // Vertical LOD transitions keep their authored topology and
                // must meet fine ground at the original height.
                for (unsigned i = 0; i < 3; ++i) {
                    const auto side = edge(points, i);
                    if (side[0] != side[1]) edges[side].transition = true;
                }
                continue;
            }
            std::array<unsigned, 3> order{0, 1, 2};
            std::ranges::sort(order, {}, [&](unsigned i) { return points[i]; });
            auto& face = faces[{points[order[0]], points[order[1]], points[order[2]]}];
            face.passes |= bit;
            if (powder_passes & bit)
                for (unsigned i = 0; i < 3; ++i) face.snow[i] += corners[order[i]]->uv1.y;
            candidates.push_back({at, &face});
        }
    }

    // One displacement surface for the base and every coincident paint pass.
    // Preserve the full gate on all-snow faces. Mixed strips tint at /256
    // even though their two paint weights nominally total 255.
    std::map<Point, float> reduced_coverage;
    std::size_t eligible_faces = 0;
    for (auto& [triangle, face] : faces) {
        if (!(face.passes & powder_passes)) continue;
        if (face.passes & ~powder_passes) {
            if (std::ranges::none_of(face.snow, [](float weight) { return weight > 0; })) continue;
            for (unsigned i = 0; i < 3; ++i) {
                const float coverage = std::min(1.f, face.snow[i] * (256.f / 255.f));
                if (coverage == 1.f) continue;
                // At a paint-pair change a corner may omit a material. Both
                // incident faces use the share that both can actually draw.
                const auto [corner, inserted] = reduced_coverage.try_emplace(triangle[i], coverage);
                if (!inserted) corner->second = std::min(corner->second, coverage);
            }
        }
        face.moving = true;
        displaced_passes_ |= face.passes;
        ++eligible_faces;
        for (unsigned i = 0; i < 3; ++i) ++edges[edge(triangle, i)].moving;
    }
    if (!eligible_faces) return false;
    std::erase_if(candidates, [](const Candidate& part) { return !part.face->moving; });
    std::set<Point> pinned;
    for (const auto& [side, use] : edges) {
        if (!use.shared()) pinned.insert(side.begin(), side.end());
    }

    const unsigned n = patch.divisions;
    const auto samples_per_face = (n + 1) * (n + 2) / 2;
    faces_.reserve(eligible_faces);
    strips_.reserve(eligible_faces * n);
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
            const auto points = footprint(corners);
            FaceKey key{{*corners[0], *corners[1], *corners[2]}, {1.f, 1.f, 1.f}, {}, {}, n};
            for (unsigned i = 0; i < 3; ++i) {
                key.pinned[i] = pinned.contains(points[i]);
                if (const auto corner = reduced_coverage.find(points[i]); corner != reduced_coverage.end())
                    key.coverage[i] = corner->second;
                const auto side = edge(points, i);
                if (edges.at(side).shared()) continue;
                const auto delta = vector(side[1]) - vector(side[0]);
                key.altitude[i] = std::abs(cross(delta, vector(points[i]) - vector(side[0]))) / glm::length(delta);
            }
            const auto& part = subdivision(key);
            for (unsigned i = 0; i < 3; ++i) vertices[triangle[i]].uv1.x = key.pinned[i] ? 0.f : key.coverage[i];
            const auto first_new_index = std::uint32_t(indices.size()), first_strip = std::uint32_t(strips_.size());
            const auto base = std::uint32_t(vertices.size());
            vertices.insert(vertices.end(), part.vertices.begin(), part.vertices.end());
            for (const auto index : part.indices) indices.push_back(index < 3 ? triangle[index] : base + index - 3);
            if (!candidate->face->recorded) {
                for (const auto& strip : part.strips)
                    strips_.push_back({strip.bounds, first_new_index + strip.index_end});
                const auto a = vector(points[0]), b = vector(points[1]), c = vector(points[2]);
                const auto low = glm::min(a, glm::min(b, c)), high = glm::max(a, glm::max(b, c));
                faces_.push_back({{low, high}, high.x, first_new_index, first_strip, std::uint32_t(strips_.size()),
                                  part.serial});
                candidate->face->recorded = true;
            }
        }
        indices.insert(indices.end(), source_indices.begin() + at, source_indices.begin() + first + count);
        ranges[pass] = {draw_first, std::uint32_t(indices.size() - draw_first)};
    }
    std::erase_if(cache_, [&](const auto& entry) { return entry.second.used != refined_; });
    std::ranges::sort(faces_, {}, [](const Footprint& face) { return face.bounds.x; });
    float right = faces_.front().bounds.z;
    for (auto& face : faces_) face.prefix_right = right = std::max(right, face.bounds.z);
    return true;
}
} // namespace boarder
