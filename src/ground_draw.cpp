#include "ground_draw.hpp"
#include "ground_visibility.hpp"
#include "world.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>

namespace boarder {
namespace {
constexpr std::size_t vertex_budget = 3'400'000, index_budget = 19'000'000;
constexpr unsigned row_sample_limit = 400;

bool same_vertex(const render::Vertex& a, const render::Vertex& b) {
    return a.position == b.position && a.normal == b.normal && a.uv0 == b.uv0 && a.uv1 == b.uv1 && a.color == b.color;
}
} // namespace

std::optional<GroundSlab> clip_ground_slab(const GroundSurface& surface, const GroundBand& band, unsigned row,
                                         glm::vec3 eye, const glm::mat4& clip_from_world) {
    const auto& span = band.rows[row];
    const double stride = double(surface.step) * (1u << band.level);
    // Select cells by their origin in the half-open world span. Ceil both
    // ends so even a non-divisor of eight assigns each cell to just one slab.
    const auto lattice = [stride](double world) { return std::ceil(world / stride); };
    const double raw_left = lattice(span.left), raw_right = lattice(span.right);
    // G 100b0f7f..0fab: reject the unclipped row, including its right sample.
    if (raw_right <= raw_left || raw_right - raw_left + 1 > row_sample_limit) return {};
    const auto bounded = [](double index, unsigned extent) {
        return unsigned(std::clamp(index, 0., double(extent)));
    };
    const auto& grid = surface.levels[band.level];
    const unsigned left = bounded(raw_left, grid.columns), right = bounded(raw_right, grid.columns);
    const unsigned top = bounded(lattice(span.z), grid.rows), bottom = bounded(lattice(double(span.z) + 8), grid.rows);
    if (left == right || top == bottom) return {};
    return GroundSlab{surface, band, row, left, right, top, bottom, eye, clip_from_world};
}

void GroundDraw::record_occluder(const std::array<std::size_t, 16>& starts) {
    Occluder occluder;
    glm::vec3 low(std::numeric_limits<float>::infinity()), high(-std::numeric_limits<float>::infinity());
    for (unsigned id = 0; id < starts.size(); ++id) {
        const auto& indices = scratch_.indices[id];
        const auto first = starts[id];
        occluder.ranges[id] = {std::uint32_t(first), std::uint32_t(indices.size() - first)};
        for (const auto index : std::span(indices).subspan(first)) {
            const auto position = scratch_.vertices[index].position;
            low = glm::min(low, position);
            high = glm::max(high, position);
        }
    }
    if (low.x > high.x) return;
    const auto minimum = glm::dvec3(low), maximum = glm::dvec3(high);
    occluder.center = (minimum + maximum) * .5;
    const auto center = glm::dvec3(occluder.center);
    occluder.radius = float(glm::length(glm::max(maximum - center, center - minimum)));
    occluders_.push_back(occluder);
}

void GroundDraw::prepare(render::IRenderer& renderer, CourseScene& scene, const GroundVisibility& visibility,
                         glm::vec3 eye, const glm::mat4& clip_from_world) {
    visible_rows.fill(0);
    part_count_ = draws = 0;
    visibility.scan(bands_);
    std::size_t total_vertices = 0, total_indices = 0;
    for (unsigned level = 0; level < bands_.size(); ++level) {
        const auto& band = bands_[level];
        auto& mesh = meshes_[level];
        scratch_.vertices.clear();
        for (auto& indices : scratch_.indices) indices.clear();
        occluders_.clear();
        for (unsigned row = 0; row < band.rows.size(); ++row) {
            const auto slab = clip_ground_slab(scene.ground_surface, band, row, eye, clip_from_world);
            if (!slab) continue;
            ++visible_rows[level];
            std::array<std::size_t, 16> starts;
            if (scene.occlusion.enabled) {
                for (unsigned id = 0; id < starts.size(); ++id) starts[id] = scratch_.indices[id].size();
            }
            // G 100b1179..11a1 emits the exposed edge triangles before the subrows.
            if (scene.ground_surface.step == 2.f && band.level < 2) append_ground_seams(scratch_, *slab);
            append_ground_runs(scratch_, *slab);
            if (scene.occlusion.enabled) record_occluder(starts);
        }
        total_vertices += scratch_.vertices.size();
        std::size_t count = 0;
        for (unsigned pass = 0; pass < scratch_.indices.size(); ++pass) {
            const auto size = scratch_.indices[pass].size();
            mesh.ranges[pass] = {std::uint32_t(count), std::uint32_t(size)};
            count += size;
            part_count_ += size != 0;
        }
        total_indices += count;
        if (total_vertices > vertex_budget || total_indices > index_budget)
            throw std::runtime_error("Terrain exceeds ground mesh budget");
        if (!count) continue; // An empty band has no draw ranges; keep its last uploaded contents.

        packed_indices_.clear();
        if (packed_indices_.capacity() < count)
            packed_indices_.reserve(std::min(index_budget, std::bit_ceil(count)));
        for (const auto& indices : scratch_.indices)
            packed_indices_.insert(packed_indices_.end(), indices.begin(), indices.end());

        if (mesh.indices != packed_indices_ || !std::ranges::equal(mesh.vertices, scratch_.vertices, same_vertex)) {
            if (mesh.handle) {
                renderer.updateMesh(mesh.handle, scratch_.vertices, packed_indices_);
            } else {
                render::MeshDesc desc;
                desc.vertices = scratch_.vertices;
                desc.indices = packed_indices_;
                desc.dynamic = true;
                desc.retainUpdates = true;
                desc.debugName = "Visible course ground";
                mesh.handle = renderer.createMesh(desc);
                if (!mesh.handle) throw std::runtime_error("Cannot upload ground mesh");
            }
            mesh.vertices.swap(scratch_.vertices);
            mesh.indices.swap(packed_indices_);
        }
        // Borrow the retained mesh only after any swap. A band overwrites its
        // buffers after the next LightOcclusion::begin has dropped these views.
        for (const auto& slab : occluders_) {
            for (unsigned id = 0; id < slab.ranges.size(); ++id) {
                const auto [first, size] = slab.ranges[id];
                if (size) scene.occlusion.submit_terrain(mesh.vertices,
                    std::span(mesh.indices).subspan(mesh.ranges[id].first + first, size), slab.center, slab.radius);
            }
        }
    }
}

void GroundDraw::submit(render::IRenderer& renderer, CourseScene& scene, double ticks) {
    draws = 0;
    std::array<glm::vec2, 16> scroll{};
    for (unsigned id = 0; id < scroll.size(); ++id) {
        if (scene.scrolling_materials & (1u << id)) scroll[id] = ground_scroll(scene.ground_velocity[id], ticks);
    }
    for (const auto& mesh : meshes_) {
        for (unsigned pass = 0; pass < mesh.ranges.size(); ++pass) {
            const auto [first, count] = mesh.ranges[pass];
            if (!count) continue;
            const unsigned id = pass % 16;
            render::DrawItem draw;
            draw.mesh = mesh.handle;
            draw.firstIndex = first;
            draw.indexCount = count;
            draw.material.lit = false;
            draw.material.baseTexture = scene.ground_surface.palette[id].texture;
            draw.material.baseOffset = scroll[id];
            if (pass >= 16) {
                draw.material.blend = render::BlendMode::Sum;
                draw.material.depthWrite = false;
                draw.sortDepth = std::numeric_limits<float>::max();
            }
            renderer.draw(draw);
            ++draws;
        }
    }
}
} // namespace boarder
