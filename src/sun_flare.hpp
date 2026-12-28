#pragma once

#include "world.hpp"

#include <array>

namespace boarder {
class DazzleProbes;

// The nine probes belong to the sun, not to the individual lens images.
class SunFlareOptics {
public:
    static constexpr unsigned max_layers = 7;
    struct Projection {
        std::size_t first_probe = 0;
        float depth = 0, half_extent = 0;
        double radius_squared = 0;
        glm::vec3 axis;
        glm::vec2 offset; // Eye-plane position before each layer's displacement.
        glm::mat3 basis;
    };

    void read(const std::vector<Setting>& light);
    unsigned count() const { return count_; }
    Projection project(const render::SceneParams& camera, int width, int height, float visibility_width,
                       DazzleProbes& probes) const;
    float exposure(const Projection& sun, const DazzleProbes& probes);
    render::DrawItem sprite(const Projection& sun, unsigned index, float exposure) const;

private:
    struct Layer {
        float size, location;
        glm::vec3 gradient;
    };
    std::array<Layer, max_layers> layers_{};
    unsigned count_ = 0;
    glm::vec3 direction_{};
    float sample_radius_ = 0, bias_ = 0, white_out_ = 0, white_out_size_ = 0;
    std::vector<unsigned char> history_;
    unsigned oldest_ = 0, sum_ = 0;
};

class SunFlare {
public:
    void load(const CourseSource& source, CourseScene& scene);
    bool active() const { return optics_.count() != 0; }
    SunFlareOptics::Projection project(const CourseScene& scene, int width, int height, float visibility_width,
                                       DazzleProbes& probes) const;
    // Draw once per view, including when the sun is offscreen: the filter is frame based.
    unsigned draw(render::IRenderer& renderer, const CourseScene& scene, const SunFlareOptics::Projection& sun,
                  const DazzleProbes& probes);

private:
    SunFlareOptics optics_;
    std::array<render::TextureHandle, SunFlareOptics::max_layers> textures_{};
    render::MeshHandle quad_ = 0;
};
} // namespace boarder
