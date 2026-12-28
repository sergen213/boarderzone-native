#pragma once

#include "dazzle.hpp"

namespace boarder {
class LampHalos {
public:
    void load(const CourseSource& source, CourseScene& scene);
    bool active() const { return quad_ != 0; }
    // Submit after solids and riders. Resolve centres after all dazzle probes are appended.
    unsigned draw_glows(render::IRenderer& renderer, const CourseScene& scene, DazzleProbes& probes,
                        float visibility_width);
    unsigned draw_centres(render::IRenderer& renderer, const CourseScene& scene, const DazzleProbes& probes);

private:
    struct Centre {
        const LampHalo* halo;
        std::size_t probe;
        glm::vec2 extent;
        float depth;
    };
    DazzleSelection selection_;
    std::vector<Centre> centres_;
    float bias_ = 0;
    render::MeshHandle quad_ = 0;
    render::TextureHandle glow_ = 0, centre_ = 0;
};
} // namespace boarder
