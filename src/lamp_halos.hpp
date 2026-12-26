#pragma once

#include "dazzle.hpp"

namespace boarder {
class LightOcclusion;

class LampHalos {
public:
    void load(const CourseSource& source, CourseScene& scene);
    // Submit after solids and riders. Returns the number of submitted sprites.
    unsigned draw(render::IRenderer& renderer, const CourseScene& scene, const LightOcclusion& occlusion,
                  const render::Rect& viewport, float visibility_width);

private:
    struct Centre {
        const LampHalo* halo;
        float depth, size;
    };
    DazzleSelection selection_;
    std::vector<Centre> centres_;
    float bias_ = 0;
    render::MeshHandle quad_ = 0;
    render::TextureHandle glow_ = 0, centre_ = 0;
};
} // namespace boarder
