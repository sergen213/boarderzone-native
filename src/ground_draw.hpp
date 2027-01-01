#pragma once

#include "deck_clearance.hpp"
#include "ground_bands.hpp"
#include "ground_far.hpp"
#include "powder_geometry.hpp"

#include <cstdint>
#include <optional>

namespace boarder {
class GroundVisibility;
struct CourseScene;

std::optional<GroundSlab> clip_ground_slab(const GroundSurface& surface, const GroundBand& band, unsigned row,
                                         glm::vec3 eye, const glm::mat4& clip_from_world);

class GroundDraw {
public:
    void prepare(hr::render::IRenderer& renderer, CourseScene& scene, const GroundVisibility& visibility,
                 glm::vec3 eye, const glm::mat4& clip_from_world);
    void submit(hr::render::IRenderer& renderer, CourseScene& scene, double ticks);
    std::uint64_t prepared_revision() const { return revision_; }
    float deck_lift(std::span<const hr::render::Vertex> deck, const glm::mat4& deck_to_world, glm::vec3 eye) const;
    // After prepare: interpolated shader seam weight on visible refined near ground, otherwise zero.
    float powder_weight(glm::vec2 xz) const;
    // The mesh powder_weight searches, null while nothing is displaced.
    const PowderGeometry* powder_mesh() const { return powder_mesh_slot_ ? &powder_ : nullptr; }
    std::size_t part_count() const { return part_count_; }
    std::array<unsigned, 3> visible_rows{};
    unsigned draws = 0;
    // Set for views wider than the installed range, whose footprint is rebuilt
    // every frame: the far band then draws the course's retained cells.
    bool retain_far = false;

private:
    struct BandMesh {
        hr::render::MeshHandle handle = 0;
        std::vector<hr::render::Vertex> vertices;
        std::vector<std::uint32_t> indices;
        GroundDrawRanges ranges{}, draw_ranges{};
        PowderPatch patch;
        unsigned powder_materials = 0;
        bool refined = false;
    };
    struct DrawSlab {
        glm::vec3 low, high;
        std::array<GroundIndexRange, 16> ranges;
    };

    void record_slab(const std::array<std::size_t, 16>& starts);

    std::array<GroundBand, 3> bands_;
    std::array<BandMesh, 3> meshes_;
    GroundFar far_;
    std::optional<unsigned> far_slot_; // Submission slot the far band takes this frame.
    GroundGeometry scratch_;
    PowderGeometry powder_;
    std::vector<std::uint32_t> packed_indices_;
    std::vector<DrawSlab> drawn_slabs_;
    std::vector<DeckTerrainSlab> deck_slabs_;
    unsigned near_mesh_slot_ = 0;
    std::optional<unsigned> powder_mesh_slot_;
    std::uint64_t revision_ = 0;
    std::size_t part_count_ = 0;
};
} // namespace boarder
