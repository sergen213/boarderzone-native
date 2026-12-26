#pragma once

#include "world_config.hpp"
#include <array>
#include <cstdint>
#include <span>

namespace boarder {
// HMG_3DE Coeff_Info belongs to one visual LOD, not a texture material.
struct MeshCoefficients {
    float ambient = 1, sun = 1;
    bool face_to_sun = false;
    glm::vec3 base{};
};
MeshCoefficients mesh_coefficients(const Settings& settings, unsigned lod);
std::uint32_t vertex_color(glm::vec3 rgb);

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
