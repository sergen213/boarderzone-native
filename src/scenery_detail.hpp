#pragma once
#include "original_graphics.hpp"

#include <glm/glm.hpp>
#include <array>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace boarder {
class Installation;
struct Setting;

// Keep authored indices for per-model settings even when a slot is absent.
struct TrimeshSlots {
    std::array<std::string, 8> models;
    std::string space;
    std::array<float, 8> pixels{};
    float minimum_pixels = 0;
    bool align_to_camera = false;

    explicit TrimeshSlots(std::span<const Setting> settings);
    unsigned first_visual() const;
};

struct SceneryBounds {
    glm::vec3 low{std::numeric_limits<float>::max()};
    glm::vec3 high{std::numeric_limits<float>::lowest()};
    void include(glm::vec3 point) {
        low = glm::min(low, point);
        high = glm::max(high, point);
    }
    glm::vec3 center() const { return (low + high) * .5f; }
};

SceneryBounds visibility_cube(glm::vec3 eye, float width);

// Half-open leaf ranges of the original scenery octree.
struct SceneryCells {
    glm::vec3 first, past;
    explicit SceneryCells(SceneryBounds bounds);
    static SceneryCells visible(glm::vec3 eye, float width);
    bool intersects(const SceneryCells& other) const;
};

// The snow mesh clips individual anchors, not the expanded billboards.
class SnowClipPlanes {
public:
    SnowClipPlanes(const glm::mat4& projection, const glm::mat4& view);
    bool visible(glm::vec3 anchor) const;

private:
    std::array<glm::dvec4, 6> planes_;
};

struct CourseQuality {
    float visibility_width = 300;
    unsigned ground_detail = 2;
    bool enable_fog = false;
    bool enable_texturing = true;
    float snowflake_amount = 1;
    bool snowflakes_lit = true;
    bool player_lit = true;
    bool ai_lit = true, ai_trail = true, ai_particles = true;
    bool player_shadow = true, ai_shadow = true;
    bool player_trail = true, player_snow_particles = true, volumetric_shadows = true;
    TextureChoice textures{TextureResolution::medium, TextureDepth::indexed};
    GameDetail preset = GameDetail::standard;
    std::optional<bool> system_resource_mipmaps;
    bool enable_mipmaps(std::span<const Setting> level = {}) const;
};
CourseQuality original_course_quality(const Installation& game, const OriginalGraphics& options = {});
// World-space placement uses installed settings, not renderer overrides.
glm::vec3 object_location_offset(const Installation& game);
struct SceneryFacingAxes {
    glm::mat3 camera, upright;
    explicit SceneryFacingAxes(const glm::mat4& view);
};

struct SceneryFacing {
    glm::mat3 basis; // Applied after the placement's uniform scale.
    float radius_factor;
};
float scenery_radius(std::span<const glm::vec3> positions, glm::vec3 center);

struct ScenerySphere {
    glm::vec3 center;
    float radius;
};
ScenerySphere live_scenery_sphere(SceneryBounds bounds, glm::vec3 anchor, float scale);

struct SceneryView {
    SceneryView(glm::vec3 eye, const glm::mat4& view, const glm::mat4& projection, int height);
    double projected_pixels(glm::vec3 center, float radius) const;
    glm::vec3 eye;
private:
    glm::vec4 right_, down_, forward_;
    glm::vec2 projection_;
    float half_height_;
};

// Patches address slices of the already welded, lit material batches in one LOD.
enum class PatchSurface { absent, depth_write, blended };
struct BakedPatch {
    static constexpr std::size_t material_limit = 256;
    std::uint32_t part, first_index, index_count;
};
std::vector<BakedPatch> baked_patch_order(std::span<const std::uint32_t> face_slots,
                                          std::span<const PatchSurface> surfaces);

struct SceneryDetail {
    struct Level {
        std::size_t end; // Cumulative number of material batches, not triangles.
        float pixels, radius;
        float distance_squared = 0;
        std::vector<BakedPatch> patches{}; // Empty when whole batches are already in order.
    };
    std::vector<Level> levels;
    float minimum_pixels = 0;
    bool baked = true, billboard = false, align_to_camera = false;
    float limit_squared = std::numeric_limits<float>::max();

    std::optional<SceneryFacing> facing(const SceneryFacingAxes& axes, const glm::mat4& placed,
                                        float scale) const;
    void resize(float projection_pixels);
    // Returns levels.size() for a model below its minimum visible size.
    std::size_t select(const SceneryView& camera, glm::vec3 center, float radius) const;
};
} // namespace boarder
