#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <glm/mat3x3.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <span>
#include <string>
#include <vector>

namespace boarder {
struct HeightField;
struct BoardFrame;
struct ReplayPair;
struct Trajectory;

struct ShadowMarker {
    std::string name, attachment;
    float radius;
};

struct ShadowLink {
    unsigned from, to;
    float from_radius, to_radius;
};

struct ShadowLight {
    glm::vec3 position, direction, color; // World position and unit vector from origin toward light.
    float intensity, range_squared; // FLT_MAX intensity selects sunlight.
};

struct ShadowCorner {
    glm::vec3 position;
    std::uint32_t color;
};

std::vector<ShadowLink> resolve_shadow_links(std::span<const ShadowMarker> markers);

// Index among observer distance bands, before clamping to available assets.
std::size_t shadow_distance_band(glm::vec3 eye, glm::vec3 rider, std::span<const float> squared_limits);

// Corners run in perimeter order, relative to the supplied rider origin.
std::array<glm::vec3, 4> board_shadow_offsets(const BoardFrame& board, glm::vec2 half_extent, glm::vec3 rider);

struct ShadowPlacement {
    glm::vec3 origin;
    glm::mat3 basis;
    // G 10087fab borrows Geometry's position scratch. The board query
    // (100a7bf0 -> 1008f2a3) rewrites it at t=1 before any terrain rays.
    // Only local and AI Geometry return different positions at those times.
    glm::vec3 cast_origin = origin;

    static ShadowPlacement recorded(const Trajectory& path, ReplayPair pair);
    // Rotate the raw rig markers and rebase the published board corners.
    std::array<glm::vec3, 4> place(std::span<glm::vec3> markers, const BoardFrame& board,
                                  glm::vec2 half_extent) const;
};

// The stream supplies a unit direction, not a light position. Return the
// world-space terrain receiver without the rider mesh's vertical offset.
glm::vec3 stream_shadow_receiver(const HeightField& grid, glm::vec3 point, glm::vec3 toward_light);

// Points and board are world-axis offsets from cast_origin. Reserve four corners
// per link plus four for the board. Returns the number of world-space corners.
std::size_t project_shadow(const HeightField& grid, const ShadowLight& light, const ShadowPlacement& placement,
                           std::span<const glm::vec3> points, std::span<const ShadowLink> links,
                           const std::array<glm::vec3, 4>& board, std::span<ShadowCorner> output);
} // namespace boarder
