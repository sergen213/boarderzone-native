#pragma once

#include "config.hpp"
#include "lamp_grid.hpp"
#include "ride_surface.hpp"
#include <glm/glm.hpp>
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace boarder {
struct SnowfallTexture {
    std::string name, format;
    int width, height;
    bool mipmaps;
    explicit SnowfallTexture(const std::vector<Setting>& settings);
};

// Detail files store a float multiplier; the native percentage, when set,
// replaces it. Neither changes the course's authored count.
unsigned snowfall_count(float authored, float detail, int percent);
glm::vec3 flake_illumination(glm::vec3 light, glm::vec3 position, glm::vec3 color, float intensity, float radius);
glm::vec3 clamp_snow_light(glm::vec3 color);
// Pack normalized RGB into the native opaque RGBA8 vertex color.
std::uint32_t snowflake_color(glm::vec3 color);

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

// G 100425e0 expands the clipped anchor along positive view X and Y.
// The snow scene's perspective maps positive view Y toward the top.
class SnowflakeQuad {
public:
    SnowflakeQuad(const glm::mat3& camera_axes, float scale)
        : right_(camera_axes[0] * scale), up_(camera_axes[1] * scale), collapsed_(scale == 0) {}

    // Native vertex order follows UVs 00, 10, 01, 11.
    std::array<glm::vec3, 4> corners(glm::vec3 anchor) const {
        if (collapsed_) return {anchor, anchor, anchor, anchor};
        return {anchor, anchor + right_, anchor + up_, anchor + right_ + up_};
    }

private:
    glm::vec3 right_, up_;
    bool collapsed_;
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
    static std::optional<SnowField> race_weather(const Installation& game, std::string_view course,
                                                 std::string_view weather, const HeightField& terrain);
    // Cold course load, before route placement: fill the origin box once from the shared stream.
    void fill_origin(std::uint32_t& seed);
    // Cycles admitted since the previous Paint, scaled by the current signed playback rate.
    void paint(glm::vec3 eye, glm::vec3 forward, unsigned cycles, float rate);
    // One live race Paint at normal playback rate, using its observer sample
    // and the shared post-route RNG. A camera move can consume draws even for zero cycles.
    void paint_race(glm::vec3 eye, glm::vec3 forward, unsigned cycles, std::uint32_t& seed);
    void seek(glm::vec3 eye, glm::vec3 forward, double tick, float wind);
    glm::vec3 center() const { return center_; }
    std::span<const SnowParticle> particles() const { return particles_; }

private:
    const HeightField& terrain_;
    glm::vec3 size_, center_{0};
    float speed_, accumulated_ = 1;
    bool initialized_ = false;
    std::uint32_t random_state_ = 1;
    struct SeekPhase {
        glm::vec3 low, drift;
    };
    std::vector<SnowParticle> particles_;
    std::vector<glm::vec3> starts_;
    std::vector<RideHeightSampler::Rows> seek_rows_;
    std::optional<SeekPhase> seek_phase_;

    static glm::vec3 random_fractions(std::uint32_t& seed);
    glm::vec3 target(glm::vec3 eye, glm::vec3 forward) const;
    float surface(glm::vec3 position) const;
    void fill(std::uint32_t& seed);
    void advance(glm::vec3 eye, glm::vec3 forward, unsigned cycles, float rate, std::uint32_t* race_seed);
    void recycle(std::uint32_t& seed);
};
} // namespace boarder
