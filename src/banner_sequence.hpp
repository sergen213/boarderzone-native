#pragma once

#include "world_config.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace surrender { struct Database; }

namespace boarder {
class Installation;

// Shared geometry and timing. Each placement owns its phase and GPU mesh.
class BannerSequence {
public:
    BannerSequence(const Installation& game, const Settings& spec);
    BannerSequence(const Settings& spec, const Settings& morph,
                   const surrender::Database& defaults, const surrender::Database& frames);

    std::vector<glm::vec2> uv;
    std::vector<std::uint32_t> indices;
    // Visibility uses the unposed default mesh's local sphere.
    glm::vec3 center;
    float radius;

    // One visible paint, before sampling. A negative tick delta runs in reverse.
    float advance(float phase, double ticks) const;
    // Absolute replay/video seek from tick zero, without the per-paint cap.
    float phase_at(double ticks) const;
    void sample(float phase, std::span<glm::vec3> positions, std::span<glm::vec3> normals) const;

private:
    struct Morph;
    void build(const Morph& morph, const surrender::Database& defaults, const surrender::Database& frames);
    float speed_;
    std::vector<float> times_;
    std::vector<glm::vec3> points_; // Frame-major, in welded vertex order.
};
} // namespace boarder
