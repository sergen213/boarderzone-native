#include "world.hpp"
#include "course_materials.hpp"
#include "material_profile.hpp"
#include "ground_bands.hpp"
#include "ground_paint.hpp"
#include "ground_row.hpp"
#include "ground_shadows.hpp"
#include "ride_forces.hpp"
#include "ride_surface.hpp"
#include "shadow_geometry.hpp"
#include "surface.hpp"
#include "terrain_occlusion.hpp"
#include "world_config.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <optional>
#include <stdexcept>

namespace boarder {
namespace {
constexpr unsigned visible_row_samples = 256;
constexpr MaterialBlend unpainted_ground{0, 0, 255, 0};

struct GroundMaterial {
    float softness = 0, trail_width = 1;
    float depth = SnowCover::default_depth, solidity = SnowCover::default_solidity;
    SnowCover::Spray spray{};
    glm::vec3 snow_albedo{};
    glm::vec2 scale{}, offset{}, velocity{};
    render::TextureHandle texture = 0;
    bool void_surface = false;
    float powder = 0;
};

// A small stratified average of the actual RGBA8 artwork. Squaring the
// normalized channels approximates linear reflectance without assuming white snow.
glm::vec3 snow_albedo(const QImage& image) {
    const int dx = (image.width() + 31) / 32, dy = (image.height() + 31) / 32;
    glm::vec3 sum(0);
    int count = 0;
    for (int y = dy / 2; y < image.height(); y += dy) {
        const auto* row = image.constScanLine(y);
        for (int x = dx / 2; x < image.width(); x += dx) {
            const auto* pixel = row + 4 * x;
            const glm::vec3 color(pixel[0], pixel[1], pixel[2]);
            sum += color * color;
            ++count;
        }
    }
    return sum / (255.f * 255.f * count);
}

void bind_ground_texture(const CourseSource& source, const std::string& config,
                         GroundMaterial& material, bool used, const CourseScene& scene) {
    const auto settings = read_settings(source.game.require(config));
    const auto profile = material_texture_profile(settings);
    if (profile.file.empty()) throw std::runtime_error("Missing texture_file in ground material: " + config);
    if (!used) return;
    // G 100c30d3–100c3247: preserve assignment order for both the
    // board's physical surface and the visual response to it.
    float player_depth = 0;
    bool explicit_depth = false;
    for (const auto& field : settings) {
        if (field.name == "snow_depth") {
            material.depth = number(field);
            explicit_depth = true;
        } else if (field.name == "snow_solidity") material.solidity = number(field);
        else if (field.name == "snow_depth_player") player_depth = number(field);
        else if (field.name == "snow_trail_width") material.trail_width = number(field);
        else if (field.name == "dust_amount") material.spray.dust = number(field);
        else if (field.name == "stream_amount") material.spray.stream = number(field);
    }
    material.softness = SnowCover::response(material.depth, player_depth, material.solidity);
    material.scale = profile.scale;
    material.offset = profile.offset;
    material.velocity = profile.velocity;
    // G 100aefd5 compares the material name, not its palette number or file.
    const auto name = ground_material_name(settings);
    material.void_surface = name == "Void material";
    // Ice, rivers and even Void can have snow depth. Replace only unmarked
    // snow profiles, never the red course paint or other user-made artwork.
    if (scene.wobble_snow && (name == "Snow00 material" || name == "Snow01 material" || name == "Powder00 material")) {
        source.textures.image(profile.file); // Still verify required installation data.
        material.powder = std::clamp(material.depth, .1f, 1.f);
    } else {
        material.texture = source.textures.texture(profile.file, {}, profile.extent, profile.mipmaps);
    }
    // Void profiles may inherit snow physics fields, but have no visible snow.
    if (scene.snow_bounce && !material.void_surface && material.softness > 0 &&
        (player_depth > 0 || (material.depth > 0 && explicit_depth)))
        material.snow_albedo = snow_albedo(source.textures.image(profile.file));
}

} // namespace

// G 100482bd–10048440 lights the spline samples before texture modulation.
// Terrain lamps are world-space, independent of camera and shader light limits.
glm::vec3 ground_light(const glm::vec3& p, const glm::vec3& normal, const CourseScene& scene,
                       const glm::vec3& ambient, const GroundShadows& shadows) {
    return ground_light(p, normal, scene, ambient, shadows.visibility(p.x, p.z));
}

glm::vec3 ground_light(const glm::vec3& p, const glm::vec3& normal, const CourseScene& scene,
                       const glm::vec3& ambient, float sun_visibility) {
    const auto& light = scene.lighting;
    const float incidence = std::max(0.f, glm::dot(normal, -light.sun.direction));
    auto rgb = ambient + light.sun.color * (incidence * sun_visibility);
    for (const auto id : scene.lamp_grid.at(p.x, p.z)) {
        const auto& lamp = scene.lamps[id];
        const auto delta = glm::dvec3(lamp.light.position) - glm::dvec3(p);
        // G 1000c600 stores X before squaring it, but spills the Y and Z squares instead.
        const glm::vec3 offset(delta);
        const float y2 = float(delta.y * delta.y), z2 = float(delta.z * delta.z);
        const float squared = float((double(y2) + z2) + double(offset.x) * offset.x);
        const double range = lamp.light.range;
        if (squared == 0 || squared > range * range) continue;

        // The .001 floor is only for attenuation. Normalize first with the HTL root,
        // store the direction, then keep the normal dot product wide through tinting.
        const glm::vec3 direction(glm::dvec3(offset) * ride_inverse_root(squared));
        const double cosine = double(direction.z) * normal.z + double(direction.y) * normal.y +
                              double(direction.x) * normal.x;
        if (!(cosine > 0)) continue;
        const double strength = (double(lamp.intensity) / std::max(squared, .001f)) * cosine;
        rgb += glm::clamp(glm::vec3(glm::dvec3(lamp.light.color) * strength), 0.f, 1.f);
    }
    return rgb;
}

namespace {
void reflect_snow(SnowPatch& patch, const SnowCover& cover, std::span<const GroundMaterial> materials,
                  float x, float z, glm::vec3 sky) {
    const auto* map = cover.map;
    const auto tile = map ? map->sample(material_index(x, cover.inverse_width, map->columns()),
                                         material_index(z, cover.inverse_depth, map->rows()))
                          : unpainted_ground;
    glm::vec3 albedo(0);
    patch.cover = 0;
    const auto add = [&](unsigned id, unsigned weight) {
        if (!weight) return; // A zero-weight palette index need not exist.
        const auto color = materials[id].snow_albedo;
        if (color == glm::vec3(0)) return;
        patch.cover += weight / 255.f;
        albedo += color * (weight / 255.f);
    };
    add(tile.first, tile.first_weight);
    add(tile.second, tile.second_weight);
    if (patch.cover) patch.reflect(sky, albedo);
}

int visible_row_stride(const HeightField& grid, float step, unsigned columns, unsigned rows) {
    if (step < 1.f || step != std::trunc(step)) return 0;
    const float ratio = step / grid.spacing;
    if (!(ratio >= 1.f || ratio == .5f || ratio == .25f)) return 0;
    // Allow for the visible sampler's right-edge probes beyond the row extent.
    if (double(step) * (double(std::max(columns, rows)) + visible_row_samples) >
        std::numeric_limits<int>::max()) return 0;
    return int(step);
}

void sample_visible_row(const HeightField& grid, int stride, int world_z, std::span<GroundSample> samples) {
    // Restart each bounded sampler operation. Do not pad the tail: its
    // count selects the original fractional and scalar sampling paths.
    for (unsigned x = 0; x < samples.size(); x += visible_row_samples)
        sample_ground_row(grid, int(x) * stride, stride, world_z,
                          samples.subspan(x, std::min<std::size_t>(visible_row_samples, samples.size() - x)));
}

void cache_ground(const CourseSource& source, CourseScene& scene, unsigned columns, unsigned rows,
                  std::span<const GroundMaterial> materials, std::span<const GroundPaint> paint,
                  const auto& ambient) {
    const unsigned levels = scene.ground_detail.levels();
    auto& surface = scene.ground_surface;
    const float step = surface.step;
    const auto& grid = source.grid;
    std::array<int, 3> strides{};
    for (unsigned level = 0; level < levels; ++level) {
        auto& lattice = surface.levels[level];
        lattice.columns = columns >> level;
        lattice.rows = rows >> level;
        const auto count = std::size_t(lattice.columns + 1) * (lattice.rows + 1);
        lattice.points.reserve(count);
        if (!paint.empty() && level + 1 < levels) lattice.seam_paint.reserve(count);
        strides[level] = visible_row_stride(grid, step * float(1u << level), lattice.columns, lattice.rows);
    }
    if (levels > 1) surface.seam_colors.reserve(std::size_t(surface.levels[1].columns + 1) * (rows / 2));

    std::vector<GroundSample> samples(std::size_t(columns) + 1);
    const auto sample_row = [&](unsigned level, unsigned near_z) {
        const float stride = step * float(1u << level), z = near_z * step;
        auto row = std::span(samples).first(surface.levels[level].columns + 1);
        if (strides[level]) {
            sample_visible_row(grid, strides[level], int(z), row);
        } else {
            for (unsigned x = 0; x < row.size(); ++x) {
                const auto point = surface_point(grid, x * stride, z);
                row[x] = {float(point.height), glm::vec3(point.normal)};
            }
        }
        return row;
    };
    const auto light = [&](float x, float z, const GroundSample& sample) {
        return ground_light({x, sample.height, z}, sample.normal, scene, ambient(x, z), source.ground_shadows);
    };
    const auto append_row = [&](unsigned level, unsigned z, const auto& point_at) {
        auto& lattice = surface.levels[level];
        for (unsigned x = 0; x <= lattice.columns; ++x)
            lattice.points.push_back(point_at(x, paint.empty() ? unpainted_ground : paint[level].sample(x, z)));
        if (!paint.empty() && level + 1 < levels)
            for (unsigned x = 0; x <= lattice.columns; ++x)
                lattice.seam_paint.push_back(paint[level + 1].sample_seam(x, z));
    };
    const auto shade_row = [&](unsigned z, std::span<const SnowPatch> snow, std::span<const glm::vec3> bounce) {
        if (!snow.empty()) {
            append_row(0, z, [&](unsigned x, MaterialBlend blend) {
                const auto& patch = snow[x];
                return GroundPoint{patch.height, patch.normal, vertex_color(patch.light + bounce[x]), blend};
            });
        }
        for (unsigned level = snow.empty() ? 0 : 1; level < levels; ++level) {
            const unsigned increment = 1u << level;
            if (z % increment) continue;
            // G 100b5df4/100adb2d: sample positions, normals and lighting
            // at the drawing stride. Aligned coarse samples need not match level zero.
            const auto row = sample_row(level, z);
            append_row(level, z >> level, [&](unsigned x, MaterialBlend blend) {
                auto rgb = light(x * (step * increment), z * step, row[x]);
                if (!bounce.empty()) rgb += bounce[x << level];
                return GroundPoint{row[x].height, row[x].normal, vertex_color(rgb), blend};
            });
        }
        if (levels > 1 && (z & 1u)) {
            // The near sidewalls ask the four-unit row bank for lighting.
            // Even near rows share their colors with the middle lattice.
            const auto row = sample_row(1, z);
            for (unsigned x = 0; x < row.size(); ++x) {
                auto rgb = light(x * (step * 2), z * step, row[x]);
                if (!bounce.empty()) rgb += bounce[x * 2];
                surface.seam_colors.push_back(vertex_color(rgb));
            }
        }
    };
    const bool bounce = scene.snow_bounce && std::ranges::any_of(materials, [](const GroundMaterial& material) {
        return material.snow_albedo != glm::vec3(0);
    });
    if (!bounce) {
        for (unsigned z = 0; z <= rows; ++z) shade_row(z, {}, {});
        return;
    }

    // Keep only one stripe of snow donors, including a halo across each
    // stripe edge. All strides use the same finest-grid bounced irradiance.
    constexpr unsigned stripe_rows = 32, halo = snow_radius;
    const std::size_t width = std::size_t(columns) + 1;
    std::vector<SnowPatch> snow;
    snow.reserve(width * std::min(rows + 1, stripe_rows + 2 * halo));
    std::vector<glm::vec3> reflected(width);
    for (unsigned top = 0; top <= rows; top += stripe_rows) {
        const unsigned end = std::min(top + stripe_rows, rows + 1);
        const unsigned first_donor = top - std::min(top, halo);
        const unsigned end_donor = std::min(end + halo, rows + 1);
        snow.clear();
        for (unsigned z = first_donor; z < end_donor; ++z) {
            const auto row = sample_row(0, z);
            for (unsigned x = 0; x <= columns; ++x) {
                const float world_x = x * step, world_z = z * step;
                const auto sky = ambient(world_x, world_z);
                auto& patch = snow.emplace_back(row[x].height, row[x].normal,
                    ground_light({world_x, row[x].height, world_z}, row[x].normal, scene, sky, source.ground_shadows),
                    glm::vec3(0), 0.f);
                reflect_snow(patch, source.cover, materials, world_x, world_z, sky);
            }
        }
        for (unsigned z = top; z < end; ++z) {
            const auto local_z = z - first_donor;
            for (unsigned x = 0; x <= columns; ++x)
                reflected[x] = snow_irradiance(snow, int(width), int(x), int(local_z), step);
            shade_row(z, std::span(snow).subspan(local_z * width, width), reflected);
        }
    }
}

template<bool Radiance>
void cache_ground_casters(CourseScene& scene, std::vector<glm::vec3>& casters) {
    const auto& surface = scene.ground_surface;
    const auto cast = [&](glm::vec3 p, glm::vec3 q, glm::vec3 r,
                          const GroundPoint& a, const GroundPoint& b, const GroundPoint& c) {
        if (!append_shadow_triangle(casters, p, q, r)) return;
        if constexpr (Radiance) {
            const auto light = triangle_light(a.color, b.color, c.color);
            scene.shadow_radiance->push_back(glm::packUnorm4x8(glm::vec4(light, 1)));
        }
    };
    const auto& near = surface.levels[0];
    for (unsigned z = 0; z < near.rows; ++z) {
        for (unsigned x = 0; x < near.columns; ++x) {
            const auto& a = near.at(x, z);
            const auto& b = near.at(x + 1, z);
            const auto& c = near.at(x + 1, z + 1);
            const auto& d = near.at(x, z + 1);
            const auto pair = GroundPair::choose(d.paint, c.paint, a.paint, b.paint);
            if (pair.base == pair.overlay && surface.palette[pair.base].void_surface) continue;
            const float left = x * surface.step, right = (x + 1) * surface.step;
            const float top = z * surface.step, bottom = (z + 1) * surface.step;
            cast({left, a.height, top}, {right, b.height, top}, {right, c.height, bottom}, a, b, c);
            cast({left, a.height, top}, {right, c.height, bottom}, {left, d.height, bottom}, a, c, d);
        }
    }
}
} // namespace

// The near lattice's baked light and spline normals as mipped textures. Each
// normal keeps X and Z with flat ground on an exact code; Y is negative (up).
void prepare_ground_maps(GroundSurface& surface, render::IRenderer& renderer) {
    const auto& near = surface.levels[0];
    std::vector<std::uint8_t> light(near.points.size() * 4), normal(near.points.size() * 4, 0);
    for (std::size_t i = 0; i < near.points.size(); ++i) {
        const auto& point = near.points[i];
        std::memcpy(&light[i * 4], &point.color, 4);
        const auto n = glm::normalize(point.normal);
        normal[i * 4] = std::uint8_t(std::lround(n.x * 127.f) + 128);
        normal[i * 4 + 1] = std::uint8_t(std::lround(n.z * 127.f) + 128);
        normal[i * 4 + 3] = 255;
    }
    const auto upload = [&](const char* label, std::span<const std::uint8_t> pixels) {
        render::TextureDesc texture;
        texture.width = near.columns + 1;
        texture.height = near.rows + 1;
        texture.wrapU = texture.wrapV = render::Wrap::Clamp;
        texture.pixels = pixels;
        texture.debugName = label;
        const auto handle = renderer.createTexture(texture);
        if (!handle) throw std::runtime_error("Cannot upload ground map: " + texture.debugName);
        for (std::uint32_t width = texture.width, height = texture.height;;
             width = std::max(width / 2, 1u), height = std::max(height / 2, 1u)) {
            surface.map_bytes += std::size_t(width) * height * 4;
            if (width == 1 && height == 1) break;
        }
        return handle;
    };
    surface.light_map = upload("Course ground light", light);
    surface.normal_map = upload("Course ground normals", normal);
}

void build_ground(CourseSource& source, CourseScene& scene, bool occlusion) {
    const auto settings = read_settings(source.game.require(source.config));
    const CourseMaterials palette(source.game, settings);
    const auto& grid = source.grid;
    std::vector<GroundMaterial> materials(palette.configs.size());
    auto& map = source.cover.map;
    // G 100b5064 normally sets both steps to two world units, independent
    // of the authored control spacing. Preserve custom fractional extents.
    float step = grid.spacing > 2 ? grid.spacing / 2 : grid.spacing;
    unsigned columns = grid.columns * (grid.spacing > 2 ? 2 : 1);
    unsigned rows = grid.rows * (grid.spacing > 2 ? 2 : 1);
    if ((grid.spacing == .5f || grid.spacing == 1) &&
        grid.columns % unsigned(2 / grid.spacing) == 0 && grid.rows % unsigned(2 / grid.spacing) == 0) {
        columns /= unsigned(2 / grid.spacing);
        rows /= unsigned(2 / grid.spacing);
        step = 2;
    }
    if (std::uint64_t(columns) * rows > 1024 * 1024)
        throw std::runtime_error("Terrain exceeds ground mesh budget");
    if (step != 2 || columns % 4 || rows % 4) scene.ground_detail = {};
    scene.ground_surface.step = step;
    // Resolve the combined budget before binding materials: the raster
    // fallback needs the installed snow albedo as well as the horizon.
    auto* casters = scene.shadow_batch(std::size_t(columns) * rows * 6);
    if (!casters) {
        scene.lighting.skyRays = 0;
        if (scene.lighting.bounceRays) {
            scene.lighting.bounceRays = 0;
            scene.snow_bounce = true;
        }
    }
    std::vector<GroundPaint> paint;
    const bool legacy_preview = palette.binary.empty() && course_mode(resource_key(source.config)) == CourseMode::Preview &&
        !source.game.files().contains(resource_key(palette.configs.front()));
    if (!legacy_preview) {
        if (!map) map = &source.replay_materials.emplace(palette.load(source.game, grid));
        unsigned used = 0;
        const unsigned levels = scene.ground_detail.levels();
        paint.reserve(levels);
        for (unsigned level = 0; level < levels; ++level) {
            const unsigned validated = paint.empty() ? 0 : paint.front().base_materials();
            used |= paint.emplace_back(source.game, palette.binary, *map, columns >> level, rows >> level,
                                       step * (1u << level), materials.size(), scene.warnings, validated).used_materials();
        }
        for (unsigned id = 0; id < materials.size(); ++id)
            bind_ground_texture(source, palette.configs[id], materials[id], used & (1u << id), scene);
        if (std::ranges::any_of(materials, [](const GroundMaterial& material) { return material.powder > 0; }))
            prepare_snow_surface(scene, source.renderer);
    } else {
        // Special has legacy texture keys, not usable Ground_2 profiles.
        if (!palette.masks.front().empty()) throw std::runtime_error("No unmasked ground material");
        for (const auto& mask : palette.masks)
            if (!mask.empty() && !source.game.files().contains(resource_key(mask)))
                scene.warnings.insert("Missing ground blend mask: " + mask);
        for (const auto& config : palette.configs)
            if (!source.game.files().contains(resource_key(config)))
                scene.warnings.insert("Missing ground material configuration: " + config);
        const auto& legacy = block(source.level, "Ground_Mesh_Resource");
        auto& base = materials.front();
        base.texture = source.textures.texture(text(legacy, "primary_texture0"));
        const glm::vec2 tiling(number(legacy, "u_tiling"), number(legacy, "v_tiling"));
        if (tiling.x <= 0 || tiling.y <= 0) throw std::runtime_error("Invalid legacy ground tiling");
        base.scale = glm::vec2(number(legacy, "pass0_u_scale"), number(legacy, "pass0_v_scale")) / tiling;
        scene.warnings.insert("Preview only: missing ground resources; displaying the legacy primary texture");
    }
    source.cover.set_world_extent(grid.columns * grid.spacing, grid.rows * grid.spacing);
    for (unsigned i = 0; i < materials.size(); ++i) {
        source.cover.softness[i] = materials[i].softness;
        source.cover.snow_depth[i] = materials[i].depth;
        source.cover.snow_solidity[i] = materials[i].solidity;
        if (materials[i].velocity != glm::vec2(0)) {
            scene.scrolling_materials |= 1u << i;
            scene.ground_velocity[i] = materials[i].velocity;
        }
        source.cover.trail_width[i] = materials[i].trail_width;
        source.cover.spray[i] = materials[i].spray;
        scene.ground_surface.palette[i] = {materials[i].scale, materials[i].offset, materials[i].texture,
                                           materials[i].void_surface, materials[i].powder,
                                           !materials[i].void_surface && materials[i].softness > 0};
    }
    if (occlusion && !scene.lighting.skyRays) {
        const TerrainOcclusion horizon(grid);
        cache_ground(source, scene, columns, rows, materials, paint,
                     [&](float x, float z) { return scene.lighting.ambient * horizon.visibility(x, z); });
    } else {
        cache_ground(source, scene, columns, rows, materials, paint,
                     [&](float, float) { return scene.lighting.ambient; });
    }
    if (scene.smooth_normals) prepare_ground_maps(scene.ground_surface, source.renderer);
    if (!casters) return;
    if (scene.shadow_radiance) cache_ground_casters<true>(scene, *casters);
    else cache_ground_casters<false>(scene, *casters);
}
} // namespace boarder
