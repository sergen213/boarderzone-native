#include "mesh_normals.hpp"

#include <glm/geometric.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <numeric>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace boarder {
namespace {
using Corner = std::uint32_t; // The HX file size limit bounds the number of corners.
constexpr Corner pending = 0xffffffffu;
constexpr Corner discarded = MeshCorners::discarded;

struct Vertex {
    Corner corner;
    unsigned bucket;
};

struct Node {
    Corner corner;
    std::uint32_t remaining; // Union of still unassigned masks in this subtree.
};

struct ShadeGroups {
    const surrender::Mesh& mesh;
    std::span<const std::uint32_t> materials;
    std::vector<Corner> shade;
    double scale;

    const surrender::Position& point(Corner c) const {
        return mesh.positions[mesh.triangles[c / 3][c % 3]];
    }

    std::uint32_t mask(Corner c) const {
        return mesh.smoothing_masks.empty() ? 0xffffffffu : mesh.smoothing_masks[c / 3];
    }

    auto vertex_key(Corner c) const {
        const auto material = materials.empty() ? 0u : materials[c / 3];
        const auto uv = [&](unsigned component) {
            return mesh.texture_coordinates.empty() ? 0.f : mesh.texture_coordinates[c / 3][2 * (c % 3) + component];
        };
        return std::tuple(point(c), material, uv(0), uv(1));
    }

    unsigned bucket(Corner c) const {
        // srModeler 10042310: truncation toward zero, including negative coordinates.
        const auto& p = point(c);
        const double hash = p[0] * scale * 12345.599609375 + p[1] * scale * 1714.3848876953125 +
                            p[2] * scale * 27561.30078125;
        return static_cast<unsigned>(static_cast<int>(hash)) & 1023u;
    }

    // A balanced spatial tree replaces the original linear bucket walks. Even a
    // fan with thousands of UV splits is claimed once, not scanned for each split.
    std::uint32_t build(std::span<Node> nodes, unsigned axis) const {
        if (nodes.empty()) return 0;
        const auto mid = nodes.size() / 2;
        std::nth_element(nodes.begin(), nodes.begin() + mid, nodes.end(), [&](Node a, Node b) {
            return point(a.corner)[axis] < point(b.corner)[axis];
        });
        const auto next = (axis + 1) % 3;
        return nodes[mid].remaining = mask(nodes[mid].corner) | build(nodes.first(mid), next) |
                                      build(nodes.subspan(mid + 1), next);
    }

    std::uint32_t claim(std::span<Node> nodes, unsigned axis, Corner source) {
        if (nodes.empty()) return 0;
        const auto mid = nodes.size() / 2;
        auto& node = nodes[mid];
        if (!(node.remaining & mask(source))) return node.remaining;
        const auto& p = point(node.corner);
        const auto& q = point(source);
        const auto close = [&](unsigned i) {
            const double delta = (p[i] - q[i]) * scale;
            // sr 1004219c keeps X on the FPU stack and spills Y and Z to float.
            return std::abs(i == 0 ? delta : static_cast<float>(delta)) < 0.0001f;
        };
        if (shade[node.corner] == pending && (mask(node.corner) & mask(source)) && close(0) && close(1) && close(2))
            shade[node.corner] = source;
        node.remaining = shade[node.corner] == pending ? mask(node.corner) : 0;
        const auto visit = [&](std::span<Node> child, bool intersects) {
            if (child.empty()) return 0u;
            return intersects ? claim(child, (axis + 1) % 3, source) : child[child.size() / 2].remaining;
        };
        const bool both = close(axis);
        node.remaining |= visit(nodes.first(mid), both || q[axis] < p[axis]);
        node.remaining |= visit(nodes.subspan(mid + 1), both || q[axis] > p[axis]);
        return node.remaining;
    }

    void match_vertices() {
        std::vector<Corner> vertices;
        for (Corner c = 0; c < shade.size(); c += 3) {
            // sr 100434b0 discards repeated positions, not merely repeated indices.
            if (point(c) == point(c + 1) || point(c + 1) == point(c + 2) || point(c) == point(c + 2)) continue;
            for (Corner i = c; i < c + 3; ++i) {
                if (mask(i)) vertices.push_back(i);
                else shade[i] = i;
            }
        }
        std::sort(vertices.begin(), vertices.end(), [&](Corner a, Corner b) {
            const auto ka = vertex_key(a), kb = vertex_key(b);
            return ka == kb ? a < b : ka < kb;
        });
        for (std::size_t i = 0; i < vertices.size();) {
            // sr 10042213: newest exact match wins immediately. It adds no
            // entry and does not extend the mask. At most 32 disjoint masks
            // can therefore survive for a given position/material/UV key.
            const auto key = vertex_key(vertices[i]);
            std::array<Corner, 32> accepted;
            std::size_t count = 0;
            do {
                const auto c = vertices[i++];
                std::size_t j = count;
                while (j && !(mask(c) & mask(accepted[j - 1]))) --j;
                if (j) shade[c] = accepted[j - 1];
                else {
                    shade[c] = pending;
                    accepted[count++] = c;
                }
            } while (i < vertices.size() && vertex_key(vertices[i]) == key);
        }
    }

    void share_shades() {
        // sr 10043cf0: unused points must not affect the hash or weld tolerance.
        double radius2 = 0;
        std::size_t count = 0;
        for (Corner c = 0; c < shade.size(); ++c) {
            if (shade[c] == discarded) continue;
            if (shade[c] == pending) ++count;
            else if (shade[c] != c) continue; // An exact duplicate.
            const auto& p = point(c);
            const double x = p[0], y = p[1], z = p[2];
            radius2 = std::max(radius2, x * x + z * z + y * y);
        }
        if (!count) return;
        scale = 1.0 / std::sqrt(radius2);
        std::vector<Vertex> sources;
        sources.reserve(count);
        std::array<std::size_t, 1025> offsets{};
        for (Corner c = 0; c < shade.size(); ++c) {
            if (shade[c] != pending) continue;
            const auto b = bucket(c);
            sources.push_back({c, b});
            ++offsets[b];
        }
        for (std::size_t i = 1; i < offsets.size(); ++i) offsets[i] += offsets[i - 1];
        std::vector<Node> nodes(count);
        for (const auto& v : sources) nodes[--offsets[v.bucket]] = {v.corner, 0};
        const auto tree = [&](unsigned b) {
            return std::span(nodes).subspan(offsets[b], offsets[b + 1] - offsets[b]);
        };
        for (unsigned b = 0; b < 1024; ++b) build(tree(b), 0);
        // The last hit down the prepended list wins: the oldest compatible
        // vertex. A split remains a source even after inheriting a shade.
        for (const auto& v : sources) claim(tree(v.bucket), 0, v.corner);
    }
};

void number_vertices(std::span<Corner> indices, bool keep_discarded) {
    Corner next = 0;
    for (Corner c = 0; c < indices.size(); ++c) {
        auto& index = indices[c];
        if (index == discarded && !keep_discarded) continue;
        index = index < c ? indices[index] : next++;
    }
}

glm::vec3 polygon_vector(glm::vec3 a, glm::vec3 b, glm::vec3 c) {
    // sr 10048578..100485ce spills the second edge, but uses its still-wide
    // Z for the X component before reloading the rounded Z for Y.
    const glm::dvec3 first = glm::dvec3(b) - glm::dvec3(a);
    const float x = c.x - a.x, y = c.y - a.y;
    const double z = double(c.z) - a.z;
    return {float(first.y * z - first.z * y),
            float(first.z * x - first.x * float(z)),
            float(first.x * y - first.y * x)};
}

std::vector<glm::vec3> shade_normals(ShadeGroups& groups, std::span<const glm::vec3> positions) {
    groups.share_shades();
    auto& shade = groups.shade;
    std::vector<glm::vec3> normals(shade.size(), glm::vec3(0));
    // sr 10048500/10048610: accumulate unnormalized cross products in face
    // order. Every link points backward, so one forward pass resolves chains.
    for (Corner c = 0; c < shade.size(); c += 3) {
        if (shade[c] == discarded) continue;
        const auto& t = groups.mesh.triangles[c / 3];
        const auto n = polygon_vector(positions[t[0]], positions[t[1]], positions[t[2]]);
        for (Corner i = c; i < c + 3; ++i) {
            shade[i] = shade[shade[i]];
            normals[shade[i]] += n;
        }
    }
    for (Corner c = 0; c < shade.size(); ++c) {
        if (shade[c] == discarded) continue;
        normals[c] = shade[c] == c ? mesh_unit_normal(normals[c]) : normals[shade[c]];
    }
    return normals;
}
} // namespace

std::vector<std::uint32_t> weld_positions(std::span<const glm::vec3> points) {
    // Cells as wide as the tolerance hold one representative at most.
    using Cell = std::array<std::int64_t, 3>;
    struct Hash {
        std::size_t operator()(const Cell& c) const {
            return std::size_t(c[0]) * 73856093u ^ std::size_t(c[1]) * 19349663u ^ std::size_t(c[2]) * 83492791u;
        }
    };
    std::unordered_map<Cell, std::uint32_t, Hash> cells;
    cells.reserve(points.size());
    std::vector<std::uint32_t> result(points.size());
    for (std::uint32_t i = 0; i < points.size(); ++i) {
        const auto p = points[i];
        const Cell cell{std::llround(p.x / weld_tolerance), std::llround(p.y / weld_tolerance),
                        std::llround(p.z / weld_tolerance)};
        std::uint32_t found = i;
        for (int near = 0; near < 27 && found == i; ++near) {
            const auto at = cells.find({cell[0] + near % 3 - 1, cell[1] + near / 3 % 3 - 1, cell[2] + near / 9 - 1});
            if (at == cells.end()) continue;
            const auto q = points[at->second];
            if (std::abs(p.x - q.x) <= weld_tolerance && std::abs(p.y - q.y) <= weld_tolerance &&
                std::abs(p.z - q.z) <= weld_tolerance)
                found = at->second;
        }
        result[i] = found;
        if (found == i) cells.try_emplace(cell, i);
    }
    return result;
}

std::vector<glm::vec3> smooth_corner_normals(std::span<const glm::vec3> corners,
                                             std::span<const std::uint32_t> masks) {
    const auto weld = weld_positions(corners);
    const auto next = [](std::uint32_t c) { return c % 3 == 2 ? c - 2 : c + 1; };
    std::vector<glm::dvec3> faces(masks.size(), glm::dvec3(0));
    std::vector<std::pair<std::uint64_t, std::uint32_t>> edges; // Welded ends, first corner.
    edges.reserve(corners.size());
    for (std::uint32_t c = 0; c < 3 * masks.size(); c += 3) {
        const glm::dvec3 a(corners[c]);
        const auto area = glm::cross(glm::dvec3(corners[c + 1]) - a, glm::dvec3(corners[c + 2]) - a);
        const auto length = glm::length(area);
        if (!(length > 0) || weld[c] == weld[c + 1] || weld[c + 1] == weld[c + 2] || weld[c] == weld[c + 2])
            continue;
        faces[c / 3] = area / length;
        for (std::uint32_t i = c; i < c + 3; ++i) {
            const auto [low, high] = std::minmax(weld[i], weld[next(i)]);
            edges.emplace_back(std::uint64_t(low) << 32 | high, i);
        }
    }
    std::ranges::sort(edges);

    std::vector<std::uint32_t> parent(corners.size());
    std::iota(parent.begin(), parent.end(), 0u);
    const auto root = [&](std::uint32_t c) {
        while (parent[c] != c) c = parent[c] = parent[parent[c]];
        return c;
    };
    const auto cosine = [](float degrees) { return std::cos(double(degrees) * std::numbers::pi / 180); };
    const double crease = cosine(crease_degrees), authored = cosine(authored_crease_degrees);
    for (std::size_t first = 0, end = 0; first < edges.size(); first = end) {
        while (end < edges.size() && edges[end].first == edges[first].first) ++end;
        for (std::size_t i = first; i < end; ++i)
            for (std::size_t j = i + 1; j < end; ++j) {
                const auto a = edges[i].second, b = edges[j].second;
                const auto one = masks[a / 3], other = masks[b / 3];
                if (glm::dot(faces[a / 3], faces[b / 3]) < (one && other && !(one & other) ? authored : crease))
                    continue;
                const bool same = weld[a] == weld[b];
                parent[root(a)] = root(same ? b : next(b));
                parent[root(next(a))] = root(same ? next(b) : b);
            }
    }

    std::vector<glm::dvec3> sums(corners.size(), glm::dvec3(0));
    for (std::uint32_t c = 0; c < 3 * masks.size(); ++c) {
        const auto& face = faces[c / 3];
        if (face == glm::dvec3(0)) continue;
        const glm::dvec3 origin(corners[c]);
        const auto to_next = glm::dvec3(corners[next(c)]) - origin;
        const auto to_previous = glm::dvec3(corners[next(next(c))]) - origin;
        const double angle = std::atan2(glm::length(glm::cross(to_next, to_previous)), glm::dot(to_next, to_previous));
        sums[root(c)] += angle * face;
    }
    std::vector<glm::vec3> normals(corners.size(), glm::vec3(0));
    for (std::uint32_t c = 0; c < 3 * masks.size(); ++c)
        if (faces[c / 3] != glm::dvec3(0)) normals[c] = mesh_unit_normal(glm::vec3(sums[root(c)]));
    return normals;
}

std::vector<std::uint32_t> mesh_render_indices(const surrender::Mesh& mesh) {
    ShadeGroups groups{mesh, mesh.material_ids, std::vector<Corner>(3 * mesh.triangles.size(), discarded), 0};
    groups.match_vertices();
    number_vertices(groups.shade, true);
    return std::move(groups.shade);
}

MeshCorners mesh_corners(const surrender::Mesh& mesh, std::span<const std::uint32_t> material_slots,
                         std::span<const glm::vec3> positions) {
    ShadeGroups groups{mesh, material_slots, std::vector<Corner>(3 * mesh.triangles.size(), discarded), 0};
    groups.match_vertices();
    MeshCorners result;
    if (positions.empty()) {
        result.indices = std::move(groups.shade);
    } else {
        // Keep the render topology before sharing shades across its seams.
        result.indices = groups.shade;
        result.normals = shade_normals(groups, positions);
    }
    number_vertices(result.indices, false);
    return result;
}

glm::vec3 batch_face_vector(glm::vec3 a, glm::vec3 b, glm::vec3 c) {
    // G 10132030 / HTL 10002240 keeps both edge differences wide.
    const glm::dvec3 origin(a);
    return glm::vec3(glm::cross(glm::dvec3(b) - origin, glm::dvec3(c) - origin));
}

glm::vec3 mesh_unit_normal(glm::vec3 sum) {
    // Generic vertex processor +218, retaining zero for cancelling faces.
    const double x = sum.x, y = sum.y, z = sum.z;
    const double length = std::sqrt(x * x + z * z + y * y);
    if (!(length > 0) || !std::isfinite(length)) return glm::vec3(0);
    return glm::vec3(glm::dvec3(sum) * (1.0 / length));
}
} // namespace boarder
