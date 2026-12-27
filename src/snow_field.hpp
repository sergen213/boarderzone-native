#pragma once

#include "config.hpp"
#include "installation.hpp"
#include "lamp_grid.hpp"
#include <glm/glm.hpp>
#include <span>

namespace boarder {
struct SnowfallTexture {
    std::string name, format;
    explicit SnowfallTexture(const std::vector<Setting>& settings);
};

// Detail files store a float multiplier; the native percentage, when set,
// replaces it. Neither changes the course's authored count.
unsigned snowfall_count(float authored, float detail, int percent);
glm::vec3 flake_illumination(glm::vec3 light, glm::vec3 position, glm::vec3 color, float intensity, float radius);
glm::vec3 clamp_snow_light(glm::vec3 color);

// G 10048670/100486c0: store sky RGB before adding the selected lamps.
// Keep the scene's lamp storage outside the particle simulation.
template<class Contribution>
class SnowLighting {
public:
    SnowLighting(const LampGrid& grid, glm::vec3 ambient, glm::vec3 sunlight, Contribution contribution)
        : grid_(grid), sky_(sunlight + ambient), contribution_(contribution) {}

    glm::vec3 sample(glm::vec3 position) const {
        auto light = sky_;
        for (const auto id : grid_.at(position.x, position.z))
            light += contribution_(id, position);
        return clamp_snow_light(light);
    }

private:
    const LampGrid& grid_;
    glm::vec3 sky_;
    Contribution contribution_;
};

struct SnowParticle {
    glm::vec3 position;
    float ground;
};

// G Global_Snowmesh. Live updates retain the box, ground samples and RNG
// between paints. DATs have no particle state, so seeks use absolute time.
class SnowField {
public:
    SnowField(const HeightField& terrain, glm::vec3 size, float speed, unsigned count);
    void paint(glm::vec3 eye, glm::vec3 forward, double tick);
    void seek(glm::vec3 eye, glm::vec3 forward, double tick, float wind);
    std::span<const SnowParticle> particles() const { return particles_; }

private:
    const HeightField& terrain_;
    glm::vec3 size_, center_{0};
    float speed_, accumulated_ = 1;
    double last_tick_ = -1;
    std::uint32_t random_state_ = 1;
    std::vector<SnowParticle> particles_;
    std::vector<glm::vec3> starts_;

    glm::vec3 random_fractions();
    glm::vec3 target(glm::vec3 eye, glm::vec3 forward) const;
    float surface(glm::vec3 position) const;
    void fill();
    void recycle();
};
} // namespace boarder
