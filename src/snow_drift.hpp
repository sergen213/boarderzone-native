#pragma once
#include "world.hpp"

namespace boarder {
// Presentation only. The course and its material map are borrowed for one draw.
class SnowDrift {
public:
    void load(const CourseSource& source);
    unsigned draw(render::IRenderer& renderer, const render::SceneParams& camera, const HeightField& terrain,
                  const SnowCover& cover, double seconds, float wind);

private:
    std::vector<render::Vertex> vertices_;
    std::vector<std::uint32_t> indices_;
    render::DrawItem drift_;
};
} // namespace boarder
