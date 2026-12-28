#include "world.hpp"
#include "ground_paint.hpp"
#include "ground_row.hpp"
#include "ground_shadows.hpp"
#include "ride_surface.hpp"
#include "shadow_geometry.hpp"
#include "surface.hpp"
#include "terrain_occlusion.hpp"
#include "world_config.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <stdexcept>

namespace boarder {
namespace {
constexpr unsigned chunk_cells = 16;
constexpr unsigned max_chunk_vertices = (chunk_cells + 1) * (chunk_cells + 1);
constexpr unsigned visible_row_samples = 256;

struct GroundMaterial {
    std::string config, blend_map;
    float softness = 0, trail_width = 1;
    float depth = SnowCover::default_depth, solidity = SnowCover::default_solidity;
    SnowCover::Spray spray{};
    glm::vec3 snow_albedo{};
    glm::vec2 scale{}, offset{}, velocity{};
    render::TextureHandle texture = 0;
    bool void_surface = false;
};

std::vector<GroundMaterial> material_list(const Installation& game, const Settings& settings) {
    std::vector<GroundMaterial> materials;
    for (const auto& entry : read_settings(game.require(text(settings, "materials_file")))) {
        if (resource_key(entry.name) != "material_entry") continue;
        auto& material = materials.emplace_back();
        const auto& config = block(entry.children, "Config_Entry");
        material.config = ground_material_file(config);
        material.blend_map = text(config, "blend_map", "");
    }
    if (materials.empty() || materials.size() > 16) throw std::runtime_error("Invalid ground material count");
    return materials;
}

struct Chunk {
    unsigned x, z, width, height;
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

void bind_ground_texture(const CourseSource& source, GroundMaterial& material, bool bounce) {
    const auto settings = read_settings(source.game.require(material.config));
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
        else if (field.name == "snow_trail_width") material.trail_width = std::clamp(number(field), 0.f, 4.f);
        else if (field.name == "dust_amount") material.spray.dust = number(field);
        else if (field.name == "stream_amount") material.spray.stream = number(field);
    }
    material.softness = SnowCover::response(material.depth, player_depth, material.solidity);
    material.scale = {number(settings, "texture_u", 0.1f), number(settings, "texture_v", 0.1f)};
    material.offset = {number(settings, "texture_u_offset", 0), number(settings, "texture_v_offset", 0)};
    material.velocity = {number(settings, "texture_u_offset_delta", 0), number(settings, "texture_v_offset_delta", 0)};
    // G 100aefd5 compares the material name, not its palette number or file.
    material.void_surface = ground_material_name(settings) == "Void material";
    const auto texture = text(settings, "texture_file");
    material.texture = source.textures.texture(texture);
    // Do not assume a snow layer for legacy/unclassified ground.
    if (bounce && material.softness > 0 &&
        (player_depth > 0 || (material.depth > 0 && explicit_depth)))
        material.snow_albedo = snow_albedo(source.textures.image(texture));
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
        const auto delta = lamp.light.position - p;
        const float squared = glm::dot(delta, delta);
        // G 1000c653–1000c703 includes the radius boundary. The distance
        // floor applies only to attenuation, not to the direction vector.
        if (squared == 0 || squared > lamp.light.range * lamp.light.range) continue;
        const auto direction = delta * (1.f / std::sqrt(squared));
        const float cosine = glm::dot(normal, direction);
        if (cosine <= 0) continue;
        const float strength = cosine * (lamp.intensity / std::max(squared, .001f));
        rgb += glm::clamp(lamp.light.color * strength, 0.f, 1.f);
    }
    return rgb;
}

namespace {
void reflect_snow(SnowPatch& patch, const SnowCover& cover, std::span<const GroundMaterial> materials,
                  float x, float z, glm::vec3 ambient) {
    const auto* map = cover.map;
    const auto tile = map ? map->sample(material_index(x, cover.inverse_width, map->columns()),
                                         material_index(z, cover.inverse_depth, map->rows()))
                          : MaterialBlend{0, 0, 255, 0};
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
    patch.reflect(ambient, albedo);
}

GroundRegion sample_chunk(const Chunk& chunk, float step, std::span<render::Vertex> vertices, const auto& shade) {
    float low = std::numeric_limits<float>::max(), high = std::numeric_limits<float>::lowest();
    for (unsigned row = 0; row <= chunk.height; ++row) {
        for (unsigned column = 0; column <= chunk.width; ++column) {
            auto& vertex = vertices[row * (chunk.width + 1) + column];
            vertex.position.x = (chunk.x + column) * step;
            vertex.position.z = (chunk.z + row) * step;
            shade(vertex, column, row);
            low = std::min(low, vertex.position.y);
            high = std::max(high, vertex.position.y);
        }
    }
    // Alpine has a finite but enormous delta on its last row. Squaring in float overflows.
    const glm::dvec3 minimum(vertices.front().position.x, low, vertices.front().position.z);
    const glm::dvec3 maximum(vertices.back().position.x, high, vertices.back().position.z);
    GroundRegion part;
    part.center = (minimum + maximum) * 0.5;
    part.half_span = glm::vec2(chunk.width, chunk.height) * (step * .5f);
    const glm::dvec3 center(part.center);
    part.radius = float(glm::length(glm::max(maximum - center, center - minimum)));
    return part;
}

// A region shares positions and lighting across its three material grids.
// Batch triangles by pass and material; reuse a vertex only if its selected
// texture and quantized weight also agree at the adjoining cell.
class GroundBatch {
    struct Cached {
        unsigned id = 16, weight = 0, index = 0;
    };
    std::array<std::vector<std::uint32_t>, 32> passes_;
    std::vector<render::Vertex> vertices_;
    std::vector<std::uint32_t> indices_;
    std::size_t first_ = 0, vertex_count_ = 0, index_count_ = 0;
public:
    void flush(render::IRenderer& renderer, CourseScene& scene) {
        if (indices_.empty()) return;
        render::MeshDesc desc;
        desc.vertices = vertices_;
        desc.indices = indices_;
        desc.debugName = "Course ground";
        const auto mesh = renderer.createMesh(desc);
        if (!mesh) throw std::runtime_error("Cannot upload ground mesh");
        scene.occlusion.mesh(mesh, vertices_, indices_, false);
        while (first_ < scene.terrain.size()) scene.terrain[first_++].draw.mesh = mesh;
        vertices_.clear();
        indices_.clear();
    }

    void add(const Chunk& chunk, std::span<const render::Vertex> samples, const GroundPaint* paint,
             unsigned step, std::span<const GroundMaterial> materials, CourseScene& scene,
             std::vector<glm::vec3>* casters) {
        std::array<std::array<Cached, max_chunk_vertices>, 2> cache;
        const unsigned stride = chunk.width + 1;
        std::array<MaterialBlend, max_chunk_vertices> tiles;
        for (unsigned z = 0; z <= chunk.height; z += step)
            for (unsigned x = 0; x <= chunk.width; x += step)
                tiles[z * stride + x] = paint ? paint->sample((chunk.x + x) / step, (chunk.z + z) / step)
                                             : MaterialBlend{0, 0, 255, 0};

        for (unsigned z = 0; z < chunk.height; z += step) {
            for (unsigned x = 0; x < chunk.width; x += step) {
                const unsigned a = z * stride + x, b = a + step * stride;
                const auto pair = GroundPair::choose(tiles[b], tiles[b + step], tiles[a], tiles[a + step]);
                const bool mixed = pair.base != pair.overlay;
                // G 100b2037, 100b225d: pure Void strips are holes. Boundaries
                // still use the two-pass path and the authored Void texture.
                if (!mixed && materials[pair.base].void_surface) continue;
                const std::array corners{a, a + step, b + step, b};
                const std::array weights{pair.weights(tiles[a]), pair.weights(tiles[a + step]),
                                         pair.weights(tiles[b + step]), pair.weights(tiles[b])};
                const bool border = step > 1 && (!x || !z || x + step == chunk.width || z + step == chunk.height);
                for (unsigned pass = 0; pass <= unsigned(mixed); ++pass) {
                    const unsigned id = pass ? pair.overlay : pair.base;
                    const auto& material = materials[id];
                    auto& list = passes_[pass * 16 + id];
                    const auto vertex = [&](unsigned i, unsigned weight) {
                        auto& last = cache[pass][i];
                        if (last.id != id || last.weight != weight) {
                            last = {id, weight, unsigned(vertices_.size())};
                            auto& v = vertices_.emplace_back(samples[i]);
                            v.uv0 = glm::vec2(v.position.x, v.position.z) * material.scale + material.offset;
                            v.color = ground_tint(v.color, weight);
                        }
                        return last.index;
                    };
                    std::array<unsigned, 4> quad;
                    for (unsigned i = 0; i < 4; ++i) quad[i] = vertex(corners[i], weights[i][pass]);
                    if (!border) {
                        // G 100b3153: current, previous, current-next, previous-next.
                        list.insert(list.end(), {quad[0], quad[1], quad[2], quad[0], quad[2], quad[3]});
                        if (casters && !pass) {
                            const auto triangle = [&](unsigned i, unsigned j) {
                                append_shadow_triangle(*casters, samples[a].position, samples[corners[i]].position,
                                                       samples[corners[j]].position);
                            };
                            triangle(1, 2);
                            triangle(2, 3);
                        }
                        continue;
                    }
                    // Keep every outer edge on the finest spline grid so two
                    // independently chosen strides meet without a T-junction.
                    const auto middle = vertex(a + step / 2 * (stride + 1), (weights[0][pass] + weights[2][pass]) / 2);
                    const bool split[]{z == 0, x + step == chunk.width, z + step == chunk.height, x == 0};
                    for (unsigned i = 0; i < 4; ++i) {
                        const auto j = (i + 1) % 4;
                        auto previous = quad[i];
                        if (split[i]) {
                            for (unsigned k = 1; k < step; ++k) {
                                const auto point = (corners[i] * (step - k) + corners[j] * k) / step;
                                const auto weight = (weights[i][pass] * (step - k) + weights[j][pass] * k) / step;
                                const auto edge = vertex(point, weight);
                                list.insert(list.end(), {middle, previous, edge});
                                previous = edge;
                            }
                        }
                        list.insert(list.end(), {middle, previous, quad[j]});
                    }
                }
            }
        }
        for (unsigned pass = 0; pass < passes_.size(); ++pass) {
            auto& list = passes_[pass];
            if (list.empty()) continue;
            auto& layer = scene.terrain.emplace_back();
            layer.material = pass % 16;
            auto& draw = layer.draw;
            draw.material.lit = false;
            draw.material.baseTexture = materials[layer.material].texture;
            if (pass >= 16) {
                draw.material.blend = render::BlendMode::Sum;
                draw.material.depthWrite = false;
                draw.sortDepth = std::numeric_limits<float>::max();
            }
            draw.firstIndex = indices_.size();
            draw.indexCount = list.size();
            indices_.insert(indices_.end(), list.begin(), list.end());
            list.clear();
        }
        if (vertex_count_ + vertices_.size() > 3'400'000 || index_count_ + indices_.size() > 19'000'000)
            throw std::runtime_error("Terrain exceeds ground mesh budget");
    }

    void finish_region(render::IRenderer& renderer, CourseScene& scene) {
        if (vertices_.size() < 65536) return;
        vertex_count_ += vertices_.size();
        index_count_ += indices_.size();
        flush(renderer, scene);
    }
};

int visible_row_stride(const HeightField& grid, float step, unsigned columns, unsigned rows) {
    if (step < 1.f || step != std::trunc(step)) return 0;
    const float ratio = step / grid.spacing;
    if (!(ratio >= 1.f || ratio == .5f || ratio == .25f)) return 0;
    // Allow for the visible sampler's right-edge probes beyond the row extent.
    if (double(step) * (double(std::max(columns, rows)) + visible_row_samples) >
        std::numeric_limits<int>::max()) return 0;
    return int(step);
}

void sample_visible_row(const HeightField& grid, int stride, unsigned z, std::span<GroundSample> samples) {
    // Use a fresh operation for each aligned block. One longer operation would
    // repeat the first 256 samples. Do not pad the last block: its count
    // selects the original fractional and scalar tail paths.
    for (unsigned x = 0; x < samples.size(); x += visible_row_samples)
        sample_ground_row(grid, int(x) * stride, stride, int(z) * stride,
                          samples.subspan(x, std::min<std::size_t>(visible_row_samples, samples.size() - x)));
}

void upload_chunks(const CourseSource& source, CourseScene& scene, const GroundShadows& shadows, float step,
                   unsigned columns, unsigned rows, std::span<const GroundMaterial> materials,
                   std::span<const GroundPaint> paint, bool occlusion) {
    auto* casters = scene.shadow_batch(std::size_t(columns) * rows * 6);
    std::vector<SnowPatch> snow;
    const bool bounce = scene.snow_bounce && std::ranges::any_of(materials, [](const GroundMaterial& material) {
        return material.snow_albedo != glm::vec3(0);
    });
    std::optional<TerrainOcclusion> horizon;
    if (occlusion) horizon.emplace(source.grid);
    const unsigned border = bounce ? snow_radius : 0;
    const int stride = visible_row_stride(source.grid, step, columns, rows);
    const auto row_width = std::size_t(columns) + 1;
    const unsigned cached_rows = std::min(rows + 1, chunk_cells + 1 + 2 * border);
    std::vector<GroundSample> geometry(stride ? row_width * cached_rows : 0);
    const auto geometry_row = [&](unsigned z) {
        return std::span(geometry).subspan(z % cached_rows * row_width, row_width);
    };
    const auto visible_at = [&](unsigned x, unsigned z) -> const GroundSample& { return geometry_row(z)[x]; };
    const auto continuous_at = [&](unsigned x, unsigned z) -> GroundSample {
        const auto surface = surface_point(source.grid, x * step, z * step);
        return {float(surface.height), glm::vec3(surface.normal)};
    };
    unsigned next_row = 0;
    GroundBatch batch;
    std::array<render::Vertex, max_chunk_vertices> vertices;
    const auto upload = [&](Chunk chunk, const auto& surface_at) {
        const auto base = std::span(vertices).first((chunk.width + 1) * (chunk.height + 1));
        // Include a halo of donors and their lamps across chunk boundaries.
        const unsigned left = chunk.x - std::min(chunk.x, border), top = chunk.z - std::min(chunk.z, border);
        const unsigned right = std::min(columns, chunk.x + chunk.width + border);
        const unsigned bottom = std::min(rows, chunk.z + chunk.height + border);
        // Select once per chunk; the original path has no per-vertex AO work.
        const auto sample = [&](const auto& ambient) {
            if (!bounce) {
                return sample_chunk(chunk, step, base, [&](render::Vertex& v, unsigned x, unsigned z) {
                    const auto& surface = surface_at(chunk.x + x, chunk.z + z);
                    v.position.y = surface.height;
                    v.normal = surface.normal;
                    const auto sky = ambient(v.position.x, v.position.z);
                    v.color = vertex_color(ground_light(v.position, v.normal, scene, sky, shadows));
                });
            }
            const unsigned width = right - left + 1;
            snow.resize(width * (bottom - top + 1));
            for (unsigned row = top; row <= bottom; ++row) {
                for (unsigned column = left; column <= right; ++column) {
                    auto& patch = snow[(row - top) * width + column - left];
                    const auto& surface = surface_at(column, row);
                    const glm::vec3 p(column * step, surface.height, row * step);
                    const auto sky = ambient(p.x, p.z);
                    patch.light = ground_light(p, surface.normal, scene, sky, shadows);
                    patch.height = surface.height;
                    patch.normal = surface.normal;
                    reflect_snow(patch, source.cover, materials, p.x, p.z, sky);
                }
            }
            return sample_chunk(chunk, step, base, [&](render::Vertex& v, unsigned column, unsigned row) {
                const unsigned x = chunk.x + column - left, z = chunk.z + row - top;
                const auto& patch = snow[z * width + x];
                v.position.y = patch.height;
                v.normal = patch.normal;
                v.color = vertex_color(patch.light + snow_irradiance(snow, width, x, z, step));
            });
        };
        auto& region = scene.regions.emplace_back(horizon
            ? sample([&](float x, float z) { return scene.lighting.ambient * horizon->visibility(x, z); })
            : sample([&](float, float) { return scene.lighting.ambient; }));
        region.ranges[0] = scene.terrain.size();
        for (unsigned level = 0; level < scene.ground_detail.levels; ++level) {
            batch.add(chunk, base, paint.empty() ? nullptr : &paint[level], 1u << level, materials, scene,
                      level == 0 ? casters : nullptr);
            region.ranges[level + 1] = scene.terrain.size();
        }
        batch.finish_region(source.renderer, scene);
    };
    for (unsigned z = 0; z < rows; z += chunk_cells) {
        const unsigned height = std::min(chunk_cells, rows - z);
        if (stride) {
            const unsigned bottom = std::min(rows, z + height + border);
            // Retain the shared border and any donor rows needed by the next band.
            for (; next_row <= bottom; ++next_row)
                sample_visible_row(source.grid, stride, next_row, geometry_row(next_row));
        }
        for (unsigned x = 0; x < columns; x += chunk_cells) {
            const Chunk chunk{x, z, std::min(chunk_cells, columns - x), height};
            if (stride) upload(chunk, visible_at);
            else upload(chunk, continuous_at);
        }
    }
    batch.flush(source.renderer, scene);
}
} // namespace

void build_ground(CourseSource& source, CourseScene& scene, bool occlusion) {
    const auto settings = read_settings(source.game.require(source.config));
    const auto path = text(settings, "material_binary_map", "");
    const auto& grid = source.grid;
    auto materials = material_list(source.game, settings);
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
    if (columns % 4 || rows % 4) scene.ground_detail = {};
    std::vector<GroundPaint> paint;
    if (!path.empty()) {
        if (!map) map = &source.replay_materials.emplace(source.game.require(path));
        const auto scale = ground_material_scale(settings);
        if (map->columns() != grid.columns * scale.x || map->rows() != grid.rows * scale.y)
            throw std::runtime_error("Ground material map dimensions do not match terrain: " + path);
        unsigned used = 0;
        paint.reserve(scene.ground_detail.levels);
        for (unsigned level = 0; level < scene.ground_detail.levels; ++level) {
            const unsigned validated = paint.empty() ? 0 : paint.front().base_materials();
            used |= paint.emplace_back(source.game, path, *map, columns >> level, rows >> level,
                                       step * (1u << level), materials.size(), scene.warnings, validated).used_materials();
        }
        for (unsigned id = 0; id < materials.size(); ++id)
            if (used & (1u << id)) bind_ground_texture(source, materials[id], scene.snow_bounce);
    } else {
        // Special names only a base layer and references three absent TGA masks.
        if (!materials.front().blend_map.empty()) throw std::runtime_error("No unmasked ground material");
        for (std::size_t index = 1; index < materials.size(); ++index) {
            const auto& mask = materials[index].blend_map;
            if (mask.empty() || source.game.files().contains(resource_key(mask)))
                throw std::runtime_error("Unsupported non-binary ground layer: " + materials[index].config);
            scene.warnings.insert("Missing ground blend mask: " + mask);
        }
        const auto& legacy = block(source.level, "Ground_Mesh_Resource");
        if (!source.game.files().contains(resource_key(materials.front().config)) && find_setting(legacy, "primary_texture0")) {
            // G 100c3eec rejects missing material files. The incomplete Special
            // course is preview-only; its old texture keys are not Ground_2 inputs.
            for (const auto& material : materials)
                if (!source.game.files().contains(resource_key(material.config)))
                    scene.warnings.insert("Missing ground material configuration: " + material.config);
            auto& base = materials.front();
            base.texture = source.textures.texture(text(legacy, "primary_texture0"));
            const glm::vec2 tiling(number(legacy, "u_tiling"), number(legacy, "v_tiling"));
            if (tiling.x <= 0 || tiling.y <= 0) throw std::runtime_error("Invalid legacy ground tiling");
            base.scale = glm::vec2(number(legacy, "pass0_u_scale"), number(legacy, "pass0_v_scale")) / tiling;
            scene.warnings.insert("Preview only: missing ground resources; displaying the legacy primary texture");
        } else {
            bind_ground_texture(source, materials.front(), scene.snow_bounce);
        }
    }
    source.cover.inverse_width = 1.f / (grid.columns * grid.spacing);
    source.cover.inverse_depth = 1.f / (grid.rows * grid.spacing);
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
    }
    scene.regions.reserve(((columns + chunk_cells - 1) / chunk_cells) * ((rows + chunk_cells - 1) / chunk_cells));
    upload_chunks(source, scene, source.ground_shadows, step, columns, rows, materials, paint, occlusion);
}
} // namespace boarder
