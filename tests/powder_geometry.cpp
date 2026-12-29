#include "powder_geometry.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <set>
#include <stdexcept>

namespace {
using namespace boarder;
using hr::render::Vertex;
using EdgeSamples = std::set<std::array<float, 4>>;

constexpr glm::vec4 active_window(0, 0, 1.f / 16.f, .2f);
constexpr glm::vec4 dirty(.5f, .5f, 3.5f, 1.5f);
constexpr unsigned powder_materials = 3; // Materials 0 and 1, but not 2.

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

float ground_y(float x, float z) {
    return .5f * x + .25f * z + .875f * std::max(0.f, x + z - 2.f);
}

struct Terrain {
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    GroundDrawRanges ranges{};
    std::array<std::vector<std::uint32_t>, 32> passes;

    void square(float x, unsigned pass) {
        const auto first = std::uint32_t(vertices.size());
        for (unsigned z : {0u, 2u}) {
            for (float u : {x, x + 2.f}) {
                const auto red = std::uint32_t(10 * u + 6 * z + (pass == 17 ? 30 : 0));
                vertices.push_back({{u, ground_y(u, float(z)), float(z)}, {.25f * u, -1, .125f * z},
                                    {.25f * u + float(pass), .25f * z}, {0, .125f * z},
                                    pass == 18 ? 0xff000000u : 0xff302000u | red});
            }
        }
        passes[pass].insert(passes[pass].end(), {first, first + 1, first + 2, first + 1, first + 3, first + 2});
    }

    Terrain() {
        square(0, 0);
        square(2, 0);
        square(8, 0);
        square(0, 17);
        square(2, 18);
        // An authored transition face lies edge-on in XZ and must survive.
        const auto first = std::uint32_t(vertices.size());
        vertices.push_back({{2, ground_y(2, 0), 0}});
        vertices.push_back({{2, ground_y(2, 1) + .2f, 1}});
        vertices.push_back({{2, ground_y(2, 2), 2}});
        passes[0].insert(passes[0].end(), {first, first + 1, first + 2});
        for (unsigned pass = 0; pass < passes.size(); ++pass) {
            ranges[pass] = {std::uint32_t(indices.size()), std::uint32_t(passes[pass].size())};
            indices.insert(indices.end(), passes[pass].begin(), passes[pass].end());
        }
    }
};

void inactive(const Terrain& source) {
    PowderGeometry refined;
    for (auto patch : {powder_patch(0, 2, dirty, {}), powder_patch(1, 4, dirty, active_window),
                       powder_patch(2, 8, dirty, active_window), powder_patch(0, 2, {}, active_window),
                       powder_patch(0, 2, {20, 20, 22, 22}, active_window)}) {
        require(!refined.refine(source.vertices, source.indices, source.ranges, patch, powder_materials),
                "An inactive, off-window or distant terrain band replaced the authored mesh");
    }
}

std::span<const std::uint32_t> draw(const PowderGeometry& mesh, unsigned pass) {
    const auto [first, count] = mesh.ranges[pass];
    return std::span(mesh.indices).subspan(first, count);
}

void preserved_triangles(const Terrain& source, const PowderGeometry& mesh) {
    // The right cell is in the patch, but it carries a fully transparent non-powder paint pass.
    // Beyond it, the untouched snow cell and LOD transition are still the exact source triangles.
    const auto base = draw(mesh, 0);
    const auto unchanged = std::span(source.passes[0]).subspan(6);
    require(base.size() > unchanged.size() && std::ranges::equal(base.last(unchanged.size()), unchanged),
            "Patch moved a non-powder paint edge, outside terrain or a vertical LOD seam");
    require(std::ranges::equal(draw(mesh, 18), source.passes[18]), "Transparent paint pass was lost or moved");
    for (const auto index : unchanged)
        require(mesh.vertices[index].position == source.vertices[index].position && mesh.vertices[index].uv1.x == 0,
                "A retained coarse triangle acquired vertex displacement");
}

std::span<const std::uint32_t> refined_square(const Terrain& source, const PowderGeometry& mesh, unsigned pass) {
    const auto indices = draw(mesh, pass);
    return pass == 0 ? indices.first(indices.size() - (source.passes[0].size() - 6)) : indices;
}

void coverage_and_interpolation(const Terrain& source, const PowderGeometry& mesh) {
    for (unsigned pass : {0u, 17u}) {
        const auto indices = refined_square(source, mesh, pass);
        double area = 0;
        bool found_fine_interior = false;
        EdgeSamples left_diagonal, right_diagonal;
        for (std::size_t i = 0; i < indices.size(); i += 3) {
            std::array<glm::vec3, 3> corners;
            for (unsigned j = 0; j < 3; ++j) corners[j] = mesh.vertices[indices[i + j]].position;
            const auto h = corners[1] - corners[0], v = corners[2] - corners[0];
            const double twice_area = double(h.x) * v.z - double(h.z) * v.x;
            require(twice_area > 0, "Fine terrain contains a degenerate or reversed triangle");
            area += twice_area * .5;
            const bool below_crease = (corners[0].x + corners[0].z + corners[1].x + corners[1].z +
                                       corners[2].x + corners[2].z) / 3.f < 2.f;
            bool interior = true;
            for (unsigned j = 0; j < 3; ++j) {
                const auto& vertex = mesh.vertices[indices[i + j]];
                const float x = vertex.position.x, y = vertex.position.y, z = vertex.position.z;
                require(std::abs(y - ground_y(x, z)) < .00001f, "A fine vertex left an original terrain plane");
                require(glm::length(vertex.normal - glm::vec3(.25f * x, -1, .125f * z)) < .00001f &&
                        glm::length(vertex.uv0 - glm::vec2(.25f * x + float(pass), .25f * z)) < .00001f &&
                        std::abs(vertex.uv1.y - .125f * z) < .00001f,
                        "Subdivision changed authored texture or normal interpolation");
                require(std::abs(float(vertex.color & 255) - (10 * x + 6 * z + (pass == 17 ? 30 : 0))) < .501f &&
                        (vertex.color >> 8) == 0xff3020u, "Barycentric vertices lost baked lighting or paint color");
                if (x == 0 || x == 2 || z == 0 || z == 2) {
                    require((x == 0 || x == 2) && (z == 0 || z == 2) && vertex.uv1.x == 0,
                            "A fine edge left a crack or T-junction at a coarse triangle");
                    interior = false;
                }
                if (std::abs(x + z - 2) < .00001f)
                    (below_crease ? left_diagonal : right_diagonal).insert({x, y, z, vertex.uv1.x});
            }
            if (interior) {
                const auto xz = [](glm::vec3 p) { return glm::vec2(p.x, p.z); };
                require(std::max({glm::length(xz(h)), glm::length(xz(v)), glm::length(xz(h - v))}) <= .12501f,
                        "Interior triangles undersample the pressure texture");
                found_fine_interior = true;
            }
        }
        require(std::abs(area - 4.0) < .00001 && found_fine_interior,
                "Fine terrain does not tile exactly the original cell");
        require(left_diagonal == right_diagonal && std::ranges::any_of(left_diagonal, [](const auto& p) { return p[3] == 1; }),
                "The moving faces disagree on shared positions or displacement along their crease");
    }
}

void mixed_layers(const Terrain& source) {
    PowderGeometry mesh;
    const auto patch = powder_patch(0, 2, dirty, active_window);
    require(mesh.refine(source.vertices, source.indices, source.ranges, patch, powder_materials),
            "Visible pressure on near powder did not replace the coarse triangles");
    preserved_triangles(source, mesh);
    coverage_and_interpolation(source, mesh);
    const auto base = refined_square(source, mesh, 0), paint = refined_square(source, mesh, 17);
    require(base.size() == paint.size(), "Coincident powder layers use different topology");
    for (std::size_t i = 0; i < base.size(); ++i) {
        const auto& a = mesh.vertices[base[i]];
        const auto& b = mesh.vertices[paint[i]];
        require(a.position == b.position && a.uv1.x == b.uv1.x, "Powder paint pass would separate from its base in depth");
    }

    bool fractional = false;
    for (std::size_t i = 0; i < base.size(); i += 3) {
        const auto& a = mesh.vertices[base[i]];
        const auto& b = mesh.vertices[base[i + 1]];
        const auto& c = mesh.vertices[base[i + 2]];
        const auto center = (a.position + b.position + c.position) / 3.f;
        const auto expected = (a.uv1.x + b.uv1.x + c.uv1.x) / 3.f;
        fractional |= expected > 0 && expected < 1;
        require(std::abs(mesh.displacement_weight({center.x, center.z}) - expected) < .00001f,
                "Contact did not interpolate the rendered triangle's displacement weight");
    }
    require(fractional && mesh.displacement_weight({1, 1}) == 1 && mesh.displacement_weight({2, 1}) == 0,
            "Contact failed to distinguish feathered, fully moving and pinned snow");
    require(mesh.displacement_weight({3, 1}) == 0 && mesh.displacement_weight({5, 1}) == 0 &&
                mesh.displacement_weight({9, 1}) == 0,
            "Mixed paint, a hole or an outside-patch surface accepted powder contact");
    require(!mesh.refine(source.vertices, source.indices, source.ranges, patch, 0) &&
                mesh.displacement_weight({1, 1}) == 0,
            "A failed rebuild retained the previous patch's contact weight");
}
} // namespace

int main() try {
    const Terrain source;
    inactive(source);
    mixed_layers(source);
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
