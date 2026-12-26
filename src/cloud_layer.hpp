#pragma once

#include "world.hpp"

namespace boarder {
class CloudLayer {
public:
    void load(const CourseSource& source, const CourseScene& scene);
    void draw(render::IRenderer& renderer, const render::SceneParams& camera, double seconds, float wind);

private:
    render::DrawItem bank_;
};
} // namespace boarder
