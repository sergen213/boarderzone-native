#pragma once
#include "surface.hpp"
#include "trajectory.hpp"
#include <glm/vec3.hpp>
#include <optional>

namespace boarder {
// Visual response only. Borrow the course's decoded map; never paint into it.
struct SnowCover {
    const MaterialMap* map = nullptr;
    float inverse_width = 0, inverse_depth = 0;
    double material_pitch = 0;
    void set_world_extent(float width, float depth);
    std::array<float, 16> softness{}, trail_width;
    static constexpr float default_depth = .4f, default_solidity = .1f;
    std::array<float, 16> snow_depth, snow_solidity;
    struct Spray { float dust, stream; };
    std::array<Spray, 16> spray{};
    SnowCover() {
        trail_width.fill(1.f);
        snow_depth.fill(default_depth);
        snow_solidity.fill(default_solidity);
    }
    static float response(float depth, float player_depth, float solidity);
    float at(float x, float z) const;
    Spray spray_at(float x, float z) const;
    double trail_depth(float x, float z) const;
    double trail_solidity(float x, float z) const;
    double filtered_trail_width(float x, float z) const;

    struct Trail { float softness, width_scale; };
    Trail trail_at(float x, float z) const;
private:
    MaterialBlend tile_at(float x, float z) const;
};

bool near_snow(const HeightField& grid, const TrackPoint& point, glm::vec3 along);

// Metres of loose snow over the ground at full softness: what a rider's deck
// and body sink into.
inline constexpr float loose_snow_depth = .165f;

struct DeckSnowContact {
    glm::vec3 point;
    SnowCover::Trail snow;
    float half_length;
};
// Visual snow support from the published deck transform, not the rider's display origin.
std::optional<DeckSnowContact> deck_snow_contact(const HeightField& grid, const SnowCover& cover,
                                                glm::vec3 center, const glm::mat3& axes, glm::vec2 half_extent);
// Derived from displayed positions, not a collision response or landing verdict.
inline constexpr unsigned landing_lookback = 12;
float landing_impact(const HeightField& grid, const TrackPoint& point, const TrackPoint& previous,
                     const glm::mat3& orientation, const TrackPoint* airborne_start);
float landing_impact(const HeightField& grid, const Trajectory& route, std::size_t index);
} // namespace boarder
