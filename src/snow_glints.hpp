#pragma once

#include "render/renderer.h"
#include <array>
#include <cstdint>

namespace boarder {
struct CourseScene;
struct CourseSource;
struct SnowCover;

// Presentation only. Prepare uploads before scene submission; draw shares the
// course depth buffer without writing to it. The course renderer owns the mesh.
class SnowGlints {
public:
    void load(const CourseSource& source);
    unsigned prepare(hr::render::IRenderer& renderer, const CourseScene& scene, const SnowCover& cover,
                     int width, int height);
    void draw(hr::render::IRenderer& renderer) const;

private:
    static constexpr unsigned capacity = 32;
    static constexpr unsigned vertices_per_glint = 5;
    static constexpr unsigned indices_per_glint = 12;
    static const std::array<std::uint32_t, capacity * indices_per_glint> indices_;
    std::array<hr::render::Vertex, capacity * vertices_per_glint> vertices_{};
    hr::render::DrawItem draw_;
};
} // namespace boarder
