#include "ground_draw.hpp"
#include "ground_visibility.hpp"
#include "snow_interaction.hpp"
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

void GroundDraw::record_slab(const std::array<std::size_t, 16>& starts) {
    constexpr float infinity = std::numeric_limits<float>::infinity();
    DrawSlab slab{glm::vec3(infinity), glm::vec3(-infinity), {}};
    for (unsigned id = 0; id < starts.size(); ++id) {
        const auto& indices = scratch_.indices[id];
        const auto first = starts[id];
        slab.ranges[id] = {std::uint32_t(first), std::uint32_t(indices.size() - first)};
        for (const auto index : std::span(indices).subspan(first)) {
            const auto position = scratch_.vertices[index].position;
            slab.low = glm::min(slab.low, position);
            slab.high = glm::max(slab.high, position);
        }
    }
    if (slab.low.x <= slab.high.x) drawn_slabs_.push_back(slab);
}

float GroundDraw::deck_lift(std::span<const render::Vertex> deck, const glm::mat4& deck_to_world, glm::vec3 eye) const {
    return deck_clearance_lift(deck, deck_to_world, meshes_[near_mesh_slot_].vertices, deck_slabs_, eye);
}

float GroundDraw::powder_weight(glm::vec2 xz) const {
    return powder_mesh_slot_ ? powder_.displacement_weight(xz) : 0.f;
}

float CourseScene::snow_rise(glm::vec2 xz) const {
    if (!snow_contacts || !snow_field) return 0.f;
    const float rise = snow_contacts->rise(xz);
    return rise != 0.f ? rise * snow_ground->powder_weight(xz) : 0.f;
}

void GroundDraw::prepare(render::IRenderer& renderer, CourseScene& scene, const GroundVisibility& visibility,
                         glm::vec3 eye, const glm::mat4& clip_from_world) {
    ++revision_;
    visible_rows.fill(0);
    part_count_ = draws = 0;
    const auto previous_powder = powder_mesh_slot_;
    powder_mesh_slot_.reset();
    far_slot_.reset();
    visibility.scan(bands_);
    deck_slabs_.clear();
    const auto near_patch = scene.snow_field
        ? powder_patch(0, scene.ground_surface.step, scene.snow_bounds, scene.lighting.snowWindow)
        : PowderPatch{};
    unsigned powder_materials = 0;
    if (near_patch.divisions) {
        for (unsigned id = 0; id < scene.ground_surface.palette.size(); ++id) {
            const auto& layer = scene.ground_surface.palette[id];
            if (layer.powder > 0 && !layer.void_surface) powder_materials |= 1u << id;
        }
    }
    std::size_t total_vertices = 0, total_indices = 0;
    for (unsigned level = 0; level < bands_.size(); ++level) {
        const auto& band = bands_[level];
        auto& mesh = meshes_[level];
        if (retain_far && band.level == 2 && !scene.ground_surface.levels[2].points.empty()) {
            far_slot_ = level;
            far_.prepare(renderer, scene.ground_surface, band, eye, clip_from_world, scene.occlusion);
            visible_rows[level] = far_.rows();
            mesh.ranges = mesh.draw_ranges = {};
            for (unsigned pass = 0; pass < mesh.ranges.size(); ++pass) {
                bool used = false;
                far_.for_each_range(pass, [&](auto, auto, auto) { used = true; });
                part_count_ += used;
            }
            continue;
        }
        const bool deck_ground = scene.display_ground == this && band.level == 0;
        const bool track_slabs = deck_ground || scene.occlusion.enabled;
        scratch_.vertices.clear();
        for (auto& indices : scratch_.indices) indices.clear();
        drawn_slabs_.clear();
        for (unsigned row = 0; row < band.rows.size(); ++row) {
            const auto slab = clip_ground_slab(scene.ground_surface, band, row, eye, clip_from_world);
            if (!slab) continue;
            ++visible_rows[level];
            std::array<std::size_t, 16> starts;
            if (track_slabs) {
                for (unsigned id = 0; id < starts.size(); ++id) starts[id] = scratch_.indices[id].size();
            }
            // G 100b1179..11a1 emits the exposed edge triangles before the subrows.
            if (scene.ground_surface.step == 2.f && band.level < 2) append_ground_seams(scratch_, *slab);
            append_ground_runs(scratch_, *slab);
            if (track_slabs) record_slab(starts);
        }
        total_vertices += scratch_.vertices.size();
        std::size_t count = 0;
        GroundDrawRanges ranges;
        for (unsigned pass = 0; pass < scratch_.indices.size(); ++pass) {
            const auto size = scratch_.indices[pass].size();
            ranges[pass] = {std::uint32_t(count), std::uint32_t(size)};
            count += size;
            part_count_ += size != 0;
        }
        total_indices += count;
        if (total_vertices > vertex_budget || total_indices > index_budget)
            throw std::runtime_error("Terrain exceeds ground mesh budget");
        if (!count) {
            mesh.ranges = mesh.draw_ranges = {};
            continue; // Keep the retained upload and its source until the band is visible again.
        }

        packed_indices_.clear();
        if (packed_indices_.capacity() < count)
            packed_indices_.reserve(std::min(index_budget, std::bit_ceil(count)));
        for (const auto& indices : scratch_.indices)
            packed_indices_.insert(packed_indices_.end(), indices.begin(), indices.end());

        const bool source_changed =
            mesh.indices != packed_indices_ || !std::ranges::equal(mesh.vertices, scratch_.vertices, same_vertex);
        if (source_changed) {
            mesh.vertices.swap(scratch_.vertices);
            mesh.indices.swap(packed_indices_);
        }
        const auto patch = band.level == 0 && powder_materials ? near_patch : PowderPatch{};
        const unsigned materials = patch.divisions ? powder_materials : 0;
        // Only the near band owns the refined mesh. If band order changes,
        // a retained GPU upload may outlive its CPU contact geometry.
        const bool refresh = source_changed || mesh.ranges != ranges || mesh.patch != patch ||
                             mesh.powder_materials != materials || (mesh.refined && previous_powder != level);
        if (refresh) {
            mesh.ranges = ranges;
            mesh.patch = patch;
            mesh.powder_materials = materials;
            const bool was_refined = mesh.refined;
            mesh.refined = materials && powder_.refine(mesh.vertices, mesh.indices, ranges, patch, materials);
            if (source_changed || mesh.refined || was_refined) {
                const auto& vertices = mesh.refined ? powder_.vertices : mesh.vertices;
                const auto& indices = mesh.refined ? powder_.indices : mesh.indices;
                if (mesh.handle) {
                    renderer.updateMesh(mesh.handle, vertices, indices);
                } else {
                    render::MeshDesc desc;
                    desc.vertices = vertices;
                    desc.indices = indices;
                    desc.dynamic = true;
                    desc.retainUpdates = true;
                    desc.debugName = "Visible course ground";
                    mesh.handle = renderer.createMesh(desc);
                    if (!mesh.handle) throw std::runtime_error("Cannot upload ground mesh");
                }
            }
            if (mesh.refined) mesh.draw_ranges = powder_.ranges;
        }
        if (!mesh.refined) mesh.draw_ranges = mesh.ranges;
        if (band.level == 0 && mesh.refined) powder_mesh_slot_ = level;
        // Borrow the retained mesh only after any swap, and drop these views
        // before preparing the next frame. Band submission order can vary by quality.
        if (deck_ground) {
            near_mesh_slot_ = level;
            if (deck_slabs_.capacity() < drawn_slabs_.size()) deck_slabs_.reserve(band.rows.size());
        }
        for (const auto& slab : drawn_slabs_) {
            DeckTerrainSlab* deck_slab = nullptr;
            if (deck_ground) deck_slab = &deck_slabs_.emplace_back(
                glm::vec2(slab.low.x, slab.low.z), glm::vec2(slab.high.x, slab.high.z));
            glm::vec3 center;
            float radius = 0;
            if (scene.occlusion.enabled) {
                const auto minimum = glm::dvec3(slab.low), maximum = glm::dvec3(slab.high);
                center = (minimum + maximum) * .5;
                const auto rounded = glm::dvec3(center);
                radius = float(glm::length(glm::max(maximum - rounded, rounded - minimum)));
            }
            for (unsigned id = 0; id < slab.ranges.size(); ++id) {
                const auto [first, size] = slab.ranges[id];
                if (!size) continue;
                const auto indices = std::span(mesh.indices).subspan(mesh.ranges[id].first + first, size);
                if (deck_slab) deck_slab->indices[id] = indices;
                if (scene.occlusion.enabled) scene.occlusion.submit_terrain(mesh.vertices, indices, center, radius);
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
    const auto& surface = scene.ground_surface;
    glm::vec4 map(0);
    if (surface.light_map) {
        // Texel centres lie on the level-zero samples.
        const glm::vec2 size(surface.levels[0].columns + 1, surface.levels[0].rows + 1);
        map = glm::vec4(1.f / (surface.step * size), .5f / size);
    }
    const auto submit_range = [&](render::MeshHandle handle, unsigned pass, std::uint32_t first,
                                  std::uint32_t count, bool displaced) {
        const unsigned id = pass % 16;
        render::DrawItem draw;
        draw.mesh = handle;
        draw.firstIndex = first;
        draw.indexCount = count;
        draw.material.lit = false;
        draw.material.groundLight = surface.light_map;
        draw.material.groundNormal = surface.normal_map;
        draw.material.groundMap = map;
        // Base and additive paint must lose the same light at a seam.
        draw.material.contactReceiver = scene.lighting.deckCount || scene.lighting.skyRays ||
                                        scene.lighting.bounceRays || scene.lighting.reflectionRays;
        const auto& layer = scene.ground_surface.palette[id];
        draw.material.snowReceiver = scene.lighting.reflectionRays && layer.snow;
        if (layer.powder > 0 && !layer.void_surface) {
            draw.material.snowPowder = layer.powder;
            draw.material.snowField = scene.snow_field;
            draw.material.powderLight = scene.powder_light;
            if (scene.sunlit_crystals) draw.material.specularColor = scene.lighting.sun.color;
            draw.material.baseTexture = scene.crystals;
            draw.material.secondTexture = scene.clods;
            draw.material.envTexture = scene.drifts;
        } else {
            draw.material.baseTexture = layer.texture;
            draw.material.baseOffset = scroll[id];
            // A hard or void paint layer retains its original shading,
            // but its vertices must follow the coincident snow layer.
            if (displaced) draw.material.snowField = scene.snow_field;
        }
        if (pass >= 16) {
            draw.material.blend = render::BlendMode::Sum;
            draw.material.depthWrite = false;
            // Finish the two-layer surface before its translucent tracks.
            draw.submitInOrder = true;
        }
        renderer.draw(draw);
        ++draws;
    };
    for (unsigned slot = 0; slot < meshes_.size(); ++slot) {
        const auto& mesh = meshes_[slot];
        for (unsigned pass = 0; pass < mesh.draw_ranges.size(); ++pass) {
            if (far_slot_ == slot) {
                far_.for_each_range(pass, [&](render::MeshHandle handle, std::uint32_t first, std::uint32_t count) {
                    submit_range(handle, pass, first, count, false);
                });
            } else if (const auto [first, count] = mesh.draw_ranges[pass]; count) {
                submit_range(mesh.handle, pass, first, count, mesh.refined && powder_.displaces(pass));
            }
        }
    }
}
} // namespace boarder
