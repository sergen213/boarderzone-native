#pragma once

#include "art_pack.hpp"
#include "world_config.hpp"
#include "ground_strip.hpp"
#include "ground_bands.hpp"
#include "ground_shadows.hpp"
#include "mesh_lighting.hpp"
#include "lamp_grid.hpp"
#include "light_occlusion.hpp"
#include "installation.hpp"
#include "model_axes.hpp"
#include "snow_contact.hpp"
#include "scenery_motion.hpp"
#include "scenery_detail.hpp"
#include "texture_color.hpp"
#include <cstdint>
#include <memory>
#include <optional>
#include "render/renderer.h"

#include <QImage>
#include <algorithm>
#include <array>
#include <glm/glm.hpp>
#include <map>
#include <set>
#include <tuple>

namespace boarder {
namespace render = hr::render;

struct ReflectionPass {
    render::TextureHandle texture = 0;
    render::TextureCoordinates coordinates = render::TextureCoordinates::EyeSphere;

    void submit(render::IRenderer& renderer, const render::DrawItem& base, float opacity_scale = 1.f) const;
};

struct BoardEffectStats {
    unsigned particles = 0, stream_triangles = 0, stream_shadow_triangles = 0, trail_segments = 0;
    unsigned powder_clumps = 0, powder_mist = 0;
    unsigned powder_triangles = 0; // of the GPU-counted draws, FrameStats::triangles lacks them
};

struct ScenePart {
    render::DrawItem draw;
    glm::vec3 center{}; // World-space (+Y down); facing planes keep the scaled local center.
    float radius = 0;
    ReflectionPass reflection;
};

struct LampHaloLayer {
    glm::vec2 scale{};
    float area = 0;
    float power = 0;
};

struct LampHalo {
    glm::vec3 position{}; // The visible bulb can differ from the point lighting the ground.
    LampHaloLayer glow, centre;
    float fade_start_squared = 0, fade_end_squared = 0;
};

struct CourseLamp {
    render::PointLight light;
    float intensity;
    LampHalo halo{};
};

struct LampCarrier {
    SceneryBounds bounds;
    std::size_t first_lamp, lamp_count;
};

// One instance selects a contiguous run of material batches in objects.
// Fences and morph streams have one run with no Trimesh detail settings.
struct SceneryInstance {
    std::size_t first, count;
    SceneryCells cells;
    std::optional<std::size_t> detail{};
    glm::vec3 center{};
    float radius = 0, scale = 1;
};

class SkyPerspective {
public:
    void read(const std::vector<Setting>& environment);
    glm::vec3 center(glm::vec3 eye) const;

private:
    float distance_ = 0;
};

class GroundDraw;
class SnowInteraction;
namespace detail { class PlumeScene; }

struct CourseScene {
    GroundSurface ground_surface;
    GroundDetail ground_detail;
    std::array<glm::vec2, 16> ground_velocity{};
    unsigned scrolling_materials = 0;
    std::vector<ScenePart> objects;
    std::vector<SceneryInstance> instances;
    std::vector<SceneryDetail> details;
    SceneryMotion motion;
    SkyPerspective sky_perspective;
    std::vector<render::DrawItem> sky; // Relative to the environment cube center.
    float sky_radius = 0; // Bounds only panels that can write scene depth.
    std::vector<CourseLamp> lamps;
    std::vector<LampCarrier> lamp_carriers;
    LightOcclusion occlusion;
    LampGrid lamp_grid;
    GroundShadows trail_shadows;
    std::set<std::string> warnings;
    render::SceneParams lighting;
    float projection_pixels = 0;
    glm::vec3 background{};
    bool snow_bounce = false, wobble_snow = false, sunlit_crystals = false;
    bool smooth_normals = false; // Enhanced lighting only; never read by riding, contact or shadow casters.
    const GroundDraw* display_ground = nullptr; // Borrowed for live board clearance at draw time.
    render::TextureHandle crystals = 0, clods = 0, drifts = 0;
    render::TextureHandle snow_field = 0;
    bool powder_shadows = false;
    render::TextureHandle powder_light = 0; // Borrowed from the visible plume for this frame only.
    glm::vec4 snow_bounds{0.f};
    float snow_refill = 0; // Metres of new cover per second.
    const SnowInteraction* snow_contacts = nullptr;
    const GroundDraw* snow_ground = nullptr; // Displaced surface, independent of deck clearance.
    float snow_rise(glm::vec2 xz) const;
    bool lamps_enabled = true, player_lit = true, enable_texturing = true;
    bool volumetric_shadows = true;
    const HeightField* shadow_grid = nullptr;
    // GPU data all riders' airborne snow reads; they keep it alive.
    mutable std::weak_ptr<detail::PlumeScene> airborne_snow;

    std::span<const CourseLamp> active_lamps() const {
        return lamps_enabled ? std::span(lamps) : std::span<const CourseLamp>{};
    }

    void light_model(MeshLighting& light, MeshLighting::Path path, const MeshCoefficients& coefficients,
                     glm::vec3 center, float radius) const {
        light.reset(path, coefficients, lighting.ambient, -lighting.sun.direction, lighting.sun.color, center, radius);
        for (const auto id : lamp_grid.at(center.x, center.z)) {
            const auto& lamp = lamps[id];
            light.add_lamp(lamp.light.position, lamp.light.color, lamp.light.range, lamp.intensity);
        }
    }
    std::optional<std::vector<glm::vec3>> shadow_triangles; // World-space triples, only during course load.
    std::optional<std::vector<std::uint32_t>> shadow_radiance; // One packed diffuse color per accepted triangle.
    std::size_t shadow_inputs = 0;

    // Bound both expansion of repeated instances and storage (108 MiB at
    // 12 bytes per vertex). Count even rejected triangles against the CPU budget.
    std::vector<glm::vec3>* shadow_batch(std::size_t vertices) {
        if (!shadow_triangles) return nullptr;
        constexpr std::size_t limit = 3 * 3'145'728;
        if (vertices > limit - shadow_inputs) {
            shadow_triangles.reset();
            shadow_radiance.reset();
            warnings.insert("Ray shadows disabled: course exceeds the shadow geometry budget");
            return nullptr;
        }
        shadow_inputs += vertices;
        auto& output = *shadow_triangles;
        const auto needed = output.size() + vertices;
        if (needed > output.capacity()) {
            output.reserve(std::min(limit, std::max(needed, 2 * output.capacity())));
            if (shadow_radiance) shadow_radiance->reserve(output.capacity() / 3);
        }
        return &output;
    }
};

// The renderer owns GPU allocations. Never load arbitrary OS paths from a game file.
class TextureLibrary {
public:
    TextureLibrary(const Installation& game, render::IRenderer& renderer, TextureChoice choice = {},
                   bool enable_mipmaps = true, bool smooth_mips = false, ArtPack art = {});
    void release_sources(bool keep_art_pack);
    std::vector<std::string> take_art_pack_resources() &&;
    render::MipFilter mesh_filter(const std::vector<Setting>& settings) const;
    // CPU lighting samples the installed RGBA8888 image, never a visual replacement.
    const QImage& image(std::string_view game_path, std::string_view format = {});
    // A zero axis retains the source extent; overrides resize original images only.
    // Mips also require the library-wide option.
    render::TextureHandle texture(std::string_view game_path, std::string_view format = {}, std::array<int, 2> extent = {},
                                  bool mipmaps = true, render::MipRounding rounding = render::MipRounding::UpForExactHalves,
                                  bool cutout = false);
    void load_coverage(LightOcclusion& occlusion);
private:
    const Installation& game_;
    render::IRenderer& renderer_;
    TextureChoice choice_;
    render::Filter filter_;
    struct CutoutSource {
        const TextureFile* file;
        TexturePrecision precision;
        std::array<int, 2> extent;
    };
    std::map<render::TextureHandle, CutoutSource> cutouts_;
    // Base-only, then one upload per MipRounding.
    static constexpr std::size_t variants = 4;
    struct Entry {
        QImage image;
        std::array<int, 2> source_extent;
        std::array<render::TextureHandle, variants> handles{};
    };
    // Keys borrow the installation's normalized names; an unchanged axis is zero.
    using CacheKey = std::tuple<std::string_view, TexturePrecision, std::array<int, 2>>;
    std::map<CacheKey, Entry> cache_;
    Entry& cached(const TextureFile& file, TexturePrecision precision, std::array<int, 2> extent = {});
    // Keep only GPU handles for replacement art. An attempted upload returning
    // zero falls back to the installed texture on every subsequent placement.
    ArtPack art_;
    std::map<std::string, std::array<std::optional<render::TextureHandle>, variants>> art_cache_;
    render::TextureHandle upload(const QImage& pixels, const std::string& name, bool mipmaps, render::MipRounding rounding);
};

struct MeshSurface {
    render::Material base;
    ReflectionPass reflection;
};

MeshSurface mesh_surface(TextureLibrary& textures, const std::vector<Setting>* settings, bool two_sided,
                         bool alpha_weighted_mips = false);

struct CourseSource {
    const Installation& game;
    const HeightField& grid;
    const std::string directory; // data/levels/village/tracks/easy/ (contains object_data.txt)
    const std::string config; // full normalized game-relative resource_config.txt name
    const std::string weather; // night, day, sunset, cloudy
    const std::vector<Setting> level; // parsed Level_Data.txt
    TextureLibrary& textures;
    render::IRenderer& renderer;
    const ModelAxes model_axes{game};
    std::optional<MaterialMap> replay_materials{};
    SnowCover cover{};
    GroundShadows ground_shadows{};
    ShadowBake* shadow_bake = nullptr; // Active only while placing objects for a missing map.
    const CourseLight light = course_light(level);
    std::uint32_t placement_seed = 1;
    bool foliage_mips = false;
    bool transparent_mips = false;
};

glm::vec3 ground_light(const glm::vec3& p, const glm::vec3& normal, const CourseScene& scene,
                       const glm::vec3& ambient, const GroundShadows& shadows);
glm::vec3 ground_light(const glm::vec3& p, const glm::vec3& normal, const CourseScene& scene,
                       const glm::vec3& ambient, float sun_visibility);
void prepare_snow_surface(CourseScene& scene, render::IRenderer& renderer);
void build_ground(CourseSource& source, CourseScene& scene, bool occlusion);
// The recording viewer also needs the camera entries in the same Object_Data.
Settings build_scenery(const CourseSource& source, CourseScene& scene);
void build_sky(const CourseSource& source, CourseScene& scene);
} // namespace boarder
