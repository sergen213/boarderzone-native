#pragma once

#include "world_config.hpp"
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <span>

namespace boarder {
struct LampEmission {
    float intensity, range;
};
std::optional<LampEmission> lamp_emission(const Settings& light);

// HMG_3DE Coeff_Info belongs to one visual LOD, not a texture material.
struct MeshCoefficients {
    float ambient = 1, sun = 1;
    bool face_to_sun = false;
    glm::vec3 base{};
};
MeshCoefficients mesh_coefficients(const Settings& settings, unsigned lod);
std::uint32_t vertex_color(glm::vec3 rgb);
glm::vec3 offset_emissive_normal(glm::vec3 normal, glm::vec3 offset, const glm::mat3& orientation);

// G 10048ce7..10048e0c: for positive melt distances, light the terrain
// contact, not the vertex. Only the ground color is saturated before blending.
template<class Sample>
glm::vec3 blend_mesh_ground(glm::vec3 mesh, glm::vec3 position, float ground_y, float melt, Sample&& sample_ground) {
    const double distance = std::abs(double(position.y) - ground_y);
    if (distance > melt) return mesh;
    const float mesh_weight = float(distance / melt);
    position.y = ground_y;
    const auto ground = glm::clamp(sample_ground(position), 0.f, 1.f);
    // HTL 100058a0 stores each sum once, with both weights supplied as floats.
    return glm::vec3(glm::dvec3(mesh) * double(mesh_weight) + glm::dvec3(ground) * double(1.f - mesh_weight));
}

// G 1000d777/1000db50: the live pass reads back the packed mesh light.
// Unlike a baked polygon it uses a signed one-unit band, even below ground.
std::uint32_t blend_live_color(std::uint32_t packed, glm::vec3 ground, float mesh_weight);

template<class Sample>
std::uint32_t fitted_live_color(glm::vec3 mesh, glm::vec3 position, float ground_y, Sample&& sample_ground) {
    const auto packed = vertex_color(mesh);
    const float distance = ground_y - position.y;
    if (distance > 1) return packed;
    position.y = ground_y;
    return blend_live_color(packed, sample_ground(position), distance > 0 ? distance : 0.f);
}

class GroundShadows;
struct HeightField;

class MeshShadowVolume {
public:
    static constexpr unsigned batch_size = 256;
    MeshShadowVolume(const GroundShadows& shadows, const HeightField& grid, std::span<const glm::vec3> positions);
    float visibility(glm::vec3 position) const;

private:
    glm::vec3 high_, inverse_extent_{};
    std::array<float, 8> corners_;
};

class MeshLighting {
public:
    enum class Path { Static, Moving, Rider };
    void reset(Path path, const MeshCoefficients& coefficients, glm::vec3 ambient, glm::vec3 to_sun,
               glm::vec3 sunlight, glm::vec3 origin, float radius);
    void add_lamp(glm::vec3 position, glm::vec3 color, float range, float intensity);
    glm::vec3 sample(glm::vec3 position, glm::vec3 normal, float visibility = 1) const;
    bool positional() const { return !points_.empty(); }

private:
    struct Light {
        glm::vec3 vector, color;
    };
    glm::vec3 origin_, base_, ambient_;
    float radius_;
    Path path_;
    Light sun_;
    std::vector<Light> points_;
};
} // namespace boarder
