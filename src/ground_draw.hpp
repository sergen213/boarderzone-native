#pragma once

#include "ground_bands.hpp"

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
    std::size_t part_count() const { return part_count_; }
    std::array<unsigned, 3> visible_rows{};
    unsigned draws = 0;

private:
    struct Range {
        std::uint32_t first = 0, count = 0;
    };
    struct BandMesh {
        hr::render::MeshHandle handle = 0;
        std::vector<hr::render::Vertex> vertices;
        std::vector<std::uint32_t> indices;
        std::array<Range, 32> ranges{};
    };
    struct Occluder {
        glm::vec3 center;
        float radius;
        std::array<Range, 16> ranges;
    };

    void record_occluder(const std::array<std::size_t, 16>& starts);

    std::array<GroundBand, 3> bands_;
    std::array<BandMesh, 3> meshes_;
    GroundGeometry scratch_;
    std::vector<std::uint32_t> packed_indices_;
    std::vector<Occluder> occluders_;
    std::size_t part_count_ = 0;
};
} // namespace boarder
