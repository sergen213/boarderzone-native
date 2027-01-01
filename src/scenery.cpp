#include "world.hpp"
#include "world_config.hpp"
#include "banner_sequence.hpp"
#include "mesh_materials.hpp"
#include "mesh_normals.hpp"
#include "placement_mask.hpp"
#include "fence_layout.hpp"
#include "career.hpp"
#include "ride_surface.hpp"
#include "shadow_bake.hpp"
#include "shadow_geometry.hpp"
#include "surrender/hx.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <stdexcept>
#include <utility>

namespace boarder {
namespace {
using glm::vec3;
using glm::vec4;

std::string folded(std::string name) {
    for (char& ch : name) if (ch >= 'A' && ch <= 'Z') ch += 'a' - 'A';
    return name;
}

struct Batch {
    MeshSurface surface;
    const QImage* ray_paint = nullptr; // Borrow the cached opaque base during placement.
    MeshCoefficients coefficients;
    std::vector<render::Vertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<std::uint32_t> masks; // HX smoothing mask per face, kept for smooth shading only.

    bool solid() const { return surface.base.blend == render::BlendMode::Opaque; }

    // Give every corner its smooth normal. A vertex that gets two, on a hard edge, splits.
    void set_corner_normals(std::span<const vec3> corners) {
        constexpr auto none = ~std::uint32_t{};
        std::vector<std::uint32_t> twins(vertices.size(), none);
        std::vector<bool> written(vertices.size());
        for (std::size_t i = 0; i < indices.size(); ++i) {
            const auto normal = corners[i];
            if (normal == vec3(0)) continue; // A degenerate face lights nothing.
            auto v = indices[i];
            while (written[v] && vertices[v].normal != normal) {
                if (twins[v] == none) {
                    twins[v] = std::uint32_t(vertices.size());
                    vertices.push_back(vertices[v]);
                    twins.push_back(none);
                    written.push_back(false);
                }
                v = twins[v];
            }
            written[v] = true;
            vertices[v].normal = normal;
            indices[i] = v;
        }
    }

    // G 10132030/101320b0 uses the converted render indices, including
    // seam splits, and computes these after terrain fitting.
    void recalculate_normals() {
        for (auto& v : vertices) v.normal = {};
        for (std::size_t i = 0; i < indices.size(); i += 3) {
            auto& a = vertices[indices[i]];
            auto& b = vertices[indices[i+1]];
            auto& c = vertices[indices[i+2]];
            const auto area = batch_face_vector(a.position, b.position, c.position);
            a.normal += area;
            b.normal += area;
            c.normal += area;
        }
        for (auto& v : vertices) v.normal = mesh_unit_normal(v.normal);
    }
};

// Enhanced lighting: shade the solid surfaces of one model level or fence together,
// across texture and material seams. Cut-outs (foliage, netting, flags) keep theirs.
void smooth_normals(std::span<Batch> batches) {
    std::vector<vec3> corners;
    std::vector<std::uint32_t> masks;
    for (const auto& batch : batches) {
        if (!batch.solid()) continue;
        for (const auto index : batch.indices) corners.push_back(batch.vertices[index].position);
        masks.insert(masks.end(), batch.masks.begin(), batch.masks.end());
    }
    const auto normals = smooth_corner_normals(corners, masks);
    std::span<const vec3> rest(normals);
    for (auto& batch : batches) {
        if (!batch.solid()) continue;
        batch.set_corner_normals(rest.first(batch.indices.size()));
        rest = rest.subspan(batch.indices.size());
    }
}

// One diffuse sample per accepted face, not the additive environment pass.
// Accumulate in double so even extreme finite HX coordinates wrap safely.
vec3 painted_centroid(const QImage& image, glm::vec2 a, glm::vec2 b, glm::vec2 c) {
    const auto texel = [](double sum, int extent) {
        const double uv = sum / 3;
        return std::min(int((uv - std::floor(uv)) * extent), extent - 1);
    };
    const int x = texel(double(a.x) + b.x + c.x, image.width());
    const int y = texel(double(a.y) + b.y + c.y, image.height());
    const auto* rgb = image.constScanLine(y) + x * 4;
    return vec3(rgb[0], rgb[1], rgb[2]) / 255.f;
}

struct ModelPart {
    Batch mesh;
    std::optional<std::size_t> previous;
};

struct Model {
    std::vector<ModelPart> parts;
    std::vector<vec3> bounds_vertices;
    // Baked space points are the tail of bounds_vertices. Live casters
    // only retain LOD0, borrowing its faces unless model conversion dropped some.
    const surrender::Mesh* caster = nullptr;
    std::vector<vec3> live_vertices;
    std::vector<surrender::Triangle> live_faces;
    SceneryBounds first_box;
    vec3 offset{}, normal_offset{};
    std::size_t detail = 0;
    std::size_t ordered_draws = 0;
    bool fit = false;
    std::optional<std::size_t> animation;

    void keep_live_faces(const surrender::Mesh& mesh, const MeshCorners& corners, std::size_t surviving) {
        caster = &mesh;
        // G 1004b4c4 reads converted polygons. A repeated-corner face
        // can still cast along its surviving edge if passed in raw.
        if (surviving == mesh.triangles.size()) return;
        live_faces.reserve(surviving);
        for (std::size_t i = 0; i < mesh.triangles.size(); ++i)
            if (corners.indices[3 * i] != MeshCorners::discarded)
                live_faces.push_back(mesh.triangles[i]);
    }
};

struct Prototype {
    std::vector<Model> models;
    std::vector<CourseLamp> lamps;
    std::optional<std::size_t> banner;
    unsigned missing_animations = 0;
    bool shadow_only = false;
};

struct Panel {
    std::vector<Batch> batches;
    FencePanel dimensions;
    float gradient_blend_height;
    std::vector<vec3> visual, space;
    std::span<const surrender::Triangle> space_faces;
    std::size_t faces;
    const CourseLamp* light = nullptr;
};

struct FencePlacement {
    struct Piece {
        int id;
        const Panel* panel;
        FenceLayout::PanelPose pose;
    };
    FenceLayout layout;
    std::vector<Piece> pieces;
};

std::optional<CourseLamp> basic_light(const Settings& light) {
    // G 100475ca–10047abe initializes these fields before applying the class settings.
    const auto emission = lamp_emission(light);
    if (!emission) return {};
    const auto offset = vector3(light, "light_offset", {-1.5f, -4.f, 0.f});
    const auto color = vector3(light, "light_color", {0.f, 1.f, 0.f});
    return CourseLamp{{offset, color, emission->range}, emission->intensity};
}

LampHalo lamp_halo(const Settings& light) {
    // G 100472a4–100475ca; the two fade keys really are spelled "dazze".
    LampHalo halo;
    halo.glow.scale = {number(light, "dazzle_scale_x", 1), number(light, "dazzle_scale_y", 1)};
    // US 100d69de / EU 100d693e suppress both layers only on a zero axis.
    if (!halo.glow.scale.x || !halo.glow.scale.y) return {};
    halo.glow.area = number(light, "dazzle_area_percent", .15f);
    halo.glow.power = number(light, "dazzle_pow", .95f);
    halo.centre.scale = {number(light, "dazzle_centre_scale_x", 1), number(light, "dazzle_centre_scale_y", 1)};
    halo.centre.area = number(light, "dazzle_centre_area_percent", .15f);
    halo.centre.power = number(light, "dazzle_centre_pow", .95f);
    halo.position = vector3(light, "dazzle_offset", vec3(0));
    const float start = number(light, "dazze_fadeout_start", 50);
    const float end = number(light, "dazze_fadeout_end", 80);
    if (start < 0 || end < start || halo.glow.area < 0 || halo.glow.area > 1 ||
        halo.centre.area < 0 || halo.centre.area > 1 || halo.glow.power < 0 || halo.centre.power < 0)
        throw std::runtime_error("Invalid lamp dazzle settings");
    // G 1003dab0 stores squared distances, not linear ramp endpoints.
    halo.fade_start_squared = start * start;
    halo.fade_end_squared = end * end;
    return halo;
}

// Keep only one transformed object or fence group, not a second course
// mesh. As in G 10133dcb / 1004b0f8, space points go through a local
// float store before the object's origin is added back for the bake.
struct BakePass {
    struct Piece {
        std::size_t first;
        std::span<const surrender::Triangle> faces;
    };
    std::vector<vec3> points;
    std::vector<Piece> pieces;
    std::size_t faces_left = 6'000'000;
    std::size_t vertices_left = 6'000'000;

    void count_vertices(std::size_t count) {
        if (count > vertices_left) throw std::runtime_error("Course exceeds shadow geometry limit");
        vertices_left -= count;
    }

    void add(std::span<const vec3> vertices, std::span<const surrender::Triangle> faces,
             SceneryBounds& bounds, const auto& transform) {
        count_vertices(vertices.size());
        if (faces.size() > faces_left) throw std::runtime_error("Course exceeds shadow geometry limit");
        faces_left -= faces.size();
        if (!faces.empty()) pieces.push_back({points.size(), faces});
        for (const auto vertex : vertices) {
            points.push_back(transform(vertex));
            bounds.include(points.back());
        }
    }

    void cast(ShadowBake& map, std::optional<vec3> center) {
        if (center)
            for (auto& p : points) p = (p - *center) + *center;
        for (const auto& piece : pieces) {
            const auto vertices = std::span(points).subspan(piece.first);
            for (const auto& face : piece.faces)
                map.triangle(vertices[face[0]], vertices[face[1]], vertices[face[2]]);
        }
        points.clear();
        pieces.clear();
    }
};

class Scenery {
    const CourseSource& source_;
    CourseScene& scene_;
    const vec3 object_offset_ = object_location_offset(source_.game);
    std::map<std::string, std::vector<const Settings*>> classes_;
    std::map<std::string, Prototype> prototypes_;
    std::map<std::string, surrender::Database> databases_;
    FenceCatalog fence_meshes_;
    std::map<int, std::optional<CourseLamp>> fence_lights_;
    std::map<int, Panel> panels_;
    BannerTextures banner_textures_;
    std::size_t fence_vertices_ = 0;
    std::size_t ordered_draws_ = 0;
    std::vector<Batch> fitted_ = std::vector<Batch>(1); // Reused storage for terrain-fitted copies.
    MeshLighting light_;
    std::vector<render::Vertex> vertices_;
    std::vector<std::uint32_t> indices_;
    std::size_t first_pending_ = 0, uploaded_vertices_ = 0, uploaded_indices_ = 0;

    void index(const Settings& definitions) {
        std::set<std::string> replaced;
        for (const auto& entry : definitions) {
            const auto name = folded(entry.name);
            if (name == "fence_mesh") {
                fence_meshes_.add(entry.children);
            } else if (name == "fence_light") {
                add_fence_light(entry.children);
            } else if (name == "animated_mesh_texture") {
                banner_textures_.define(entry.children);
            } else {
                auto& blocks = classes_[name];
                // A weather definition supersedes the shared definition, but
                // repeated blocks in one file are separate parts of the model.
                if (replaced.insert(name).second) blocks.clear();
                blocks.push_back(&entry.children);
            }
        }
    }
    void add_fence_light(const Settings& light) {
        const float id = number(light, "idx", 0);
        if (!(id >= 0 && id <= 255) || std::trunc(id) != id)
            throw std::runtime_error("Invalid Fence_Light index");
        // US 100e330b / EU 100e326b register a definition even if disabled.
        const auto [slot, inserted] = fence_lights_.try_emplace(int(id));
        if (!inserted) throw std::runtime_error("Duplicate Fence_Light index " + std::to_string(int(id)));
        if (!number(light, "light_on", 1)) return;

        // G 1001d72c always creates a Basic_Light, regardless of light_type.
        slot->second = basic_light(light);
        if (slot->second) slot->second->halo = lamp_halo(light);
    }

    Settings read(std::string_view path) const { return read_settings(source_.game.require(path)); }

    const surrender::Database& database(const std::string& path) {
        const auto key = resource_key(path);
        auto it = databases_.find(key);
        if (it == databases_.end())
            it = databases_.emplace(key, surrender::load_hx(source_.game.require(key))).first;
        return it->second;
    }

    static const surrender::Mesh& named_mesh(const surrender::Database& db, const std::string& name) {
        const auto found = std::ranges::find_if(db.meshes, [&](const auto& m) { return folded(m.name) == name; });
        if (found == db.meshes.end()) throw std::runtime_error("No HX object named " + name);
        return *found;
    }

    std::vector<Batch> geometry(const surrender::Database& db, const surrender::Mesh& mesh,
                                const Settings& materials, bool two_sided, std::span<const vec3> positions,
                                bool baked, MeshCoefficients coefficients, bool alpha_weighted_mips,
                                Model* live_caster = nullptr, std::vector<BakedPatch>* patches = nullptr) {
        const auto& name = mesh.name;
        if (mesh.triangles.empty() || mesh.texture_coordinates.size() != mesh.triangles.size() ||
            mesh.material_ids.size() != mesh.triangles.size())
            throw std::runtime_error("Incomplete render mesh: " + name);

        const MeshMaterials bindings(db, mesh, materials, BakedPatch::material_limit);
        for (const auto& [id, slot] : bindings.material_by_id)
            if (!bindings.entries[slot])
                scene_.warnings.insert(name + ": HX material " + std::to_string(id) +
                                       " uses the untextured SurRender default");

        std::vector<Batch> batches(bindings.entries.size());
        // HMG 100048ef writes the resolved material, not the HX ID, into
        // each corner before srModeler compares render vertices.
        std::vector<std::uint32_t> face_materials;
        face_materials.reserve(mesh.material_ids.size());
        for (const auto id : mesh.material_ids) face_materials.push_back(bindings.material_by_id.at(id));
        const auto corners = mesh_corners(mesh, face_materials, baked ? std::span<const vec3>{} : positions);
        std::vector<std::uint32_t> local;
        local.reserve(corners.indices.size());
        std::optional<std::uint32_t> first_slot;
        std::size_t surviving_faces = 0;
        for (std::size_t i = 0; i < mesh.triangles.size(); ++i) {
            if (corners.indices[3 * i] == MeshCorners::discarded) continue;
            const auto slot = face_materials[i];
            if (patches) face_materials[surviving_faces] = slot;
            ++surviving_faces;
            if (!first_slot) first_slot = slot;
            auto& batch = batches[slot];
            const auto& face = mesh.triangles[i];
            const auto& uv = mesh.texture_coordinates[i];
            for (unsigned j = 0; j < 3; ++j) {
                const auto corner = i * 3 + j;
                const auto index = corners.indices[corner];
                if (index == local.size()) {
                    local.push_back(std::uint32_t(batch.vertices.size()));
                    auto& vertex = batch.vertices.emplace_back();
                    vertex.position = positions[face[j]];
                    vertex.uv0 = {uv[j * 2], -uv[j * 2 + 1]};
                    if (!baked) vertex.normal = corners.normals[corner];
                }
                batch.indices.push_back(local[index]);
            }
            if (scene_.smooth_normals)
                batch.masks.push_back(mesh.smoothing_masks.empty() ? ~std::uint32_t{} : mesh.smoothing_masks[i]);
        }
        for (std::size_t i = 0; i < batches.size(); ++i) {
            auto& batch = batches[i];
            if (batch.vertices.empty()) continue;
            try {
                batch.surface = mesh_surface(source_.textures, bindings.entries[i], two_sided, alpha_weighted_mips);
                if (scene_.shadow_radiance && batch.surface.base.blend == render::BlendMode::Opaque &&
                    batch.surface.base.baseTexture) {
                    const auto& material = *bindings.entries[i];
                    batch.ray_paint = &source_.textures.image(text(material, "texture"), mesh_texture_format(material));
                }
                batch.coefficients = coefficients;
                if (baked) batch.recalculate_normals();
            } catch (const std::runtime_error& error) {
                scene_.warnings.insert(name + ": " + error.what());
                batch.vertices.clear();
            }
        }
        if (live_caster && first_slot) {
            // G 1004b2bc rejects the entire model for an additive shader
            // on either pass (HMG 10013590 / 1001378f). sr 100444cf..1004458c
            // uses the first face for the model shader even with per-face
            // overrides. Ordinary transparency and alpha tests still cast.
            const auto& surface = batches[*first_slot].surface;
            if (surface.base.blend != render::BlendMode::Sum && !surface.reflection.texture)
                live_caster->keep_live_faces(mesh, corners, surviving_faces);
        }
        if (patches && batches.size() > 1) {
            std::array<PatchSurface, BakedPatch::material_limit + 1> surfaces;
            for (std::size_t i = 0; i < batches.size(); ++i) {
                const auto& batch = batches[i];
                surfaces[i] = batch.vertices.empty() ? PatchSurface::absent :
                              batch.surface.base.depthWrite ? PatchSurface::depth_write : PatchSurface::blended;
            }
            *patches = baked_patch_order(std::span(face_materials).first(surviving_faces),
                                         std::span(surfaces).first(batches.size()));
        }
        std::erase_if(batches, [](const Batch& batch) { return batch.vertices.empty(); });
        return batches;
    }

    void append_positions(std::vector<vec3>& positions, const surrender::Mesh& mesh, vec3 scale) const {
        positions.reserve(positions.size() + mesh.positions.size());
        for (const auto& p : mesh.positions) positions.push_back(source_.model_axes.position(mesh, p, scale));
    }

    Model load_mesh(const Settings& spec, bool second, ModelSource source, bool alpha_weighted_mips) {
        const bool billboard = source == ModelSource::billboard;
        const auto config = read(text(spec, second ? "trimesh_file_2" : "trimesh_file"));
        const auto materials = read(text(spec, second ? "material_file_2" : "material_file"));
        const auto& db = database(text(config, "hx_file"));
        const auto scale = vector3(config, "scale", vec3(.01f));
        const bool two_sided = billboard || number(spec, second ? "two_sided_2" : "two_sided", 0) != 0;
        const auto policy = model_policy(spec, source, second);
        Model model;
        model.offset = policy.offset;
        model.fit = policy.fit;
        // G 100d57ed (EU 100d574d) binds this only on the regular live mesh
        // route. Baked definitions and 2D mesh instances never pass it here.
        if (!policy.bake && !billboard) model.normal_offset = vector3(spec, "normal_offset", vec3(0));
        SceneryDetail detail;
        detail.baked = policy.bake;
        detail.billboard = billboard;
        TrimeshSlots mesh_slots(config);
        // HMG US 1001213c / EU 100120fc sets the flag on live instances.
        // Game-baked polygon meshes submit vertices without that instance.
        detail.align_to_camera = !policy.bake && mesh_slots.align_to_camera;
        detail.minimum_pixels = mesh_slots.minimum_pixels;
        // A gap repeats the next model; one copy suffices for the reverse scan.
        const auto first = mesh_slots.first_visual();
        for (auto level = first; level < mesh_slots.models.size(); ++level) {
            if (mesh_slots.models[level].empty()) continue;
            const auto name = folded(std::move(mesh_slots.models[level]));
            try {
                const auto& mesh = named_mesh(db, name);
                const auto pixels = mesh_slots.pixels[level];
                const auto start = model.bounds_vertices.size();
                append_positions(model.bounds_vertices, mesh, scale);
                const auto vertices = std::span(model.bounds_vertices).subspan(start);
                auto* live_caster = source_.shadow_bake && level == first && !policy.bake ? &model : nullptr;
                std::vector<BakedPatch> patches;
                auto batches = geometry(db, mesh, materials, two_sided, vertices, policy.bake,
                                        mesh_coefficients(config, level), alpha_weighted_mips, live_caster,
                                        policy.bake ? &patches : nullptr);
                if (batches.empty()) throw std::runtime_error("No drawable materials for " + name);
                if (scene_.smooth_normals) smooth_normals(batches);
                SceneryBounds bounds;
                for (const auto vertex : vertices) bounds.include(vertex);
                if (level == first) model.first_box = bounds;
                for (auto& batch : batches) model.parts.push_back({std::move(batch), {}});
                model.ordered_draws = std::max(model.ordered_draws, patches.size());
                detail.levels.push_back({model.parts.size(), pixels, scenery_radius(vertices, bounds.center()),
                                         0, std::move(patches)});
                if (live_caster && live_caster->caster) model.live_vertices.swap(model.bounds_vertices);
            } catch (const std::runtime_error& error) {
                if (level == first) throw;
                scene_.warnings.insert(name + ": " + error.what());
            }
        }
        // G 10133650 includes all baked visuals AND space vertices. HMG
        // 10011500 registers only the space mesh for a live Trimesh.
        if (!detail.baked) model.bounds_vertices.clear();
        const auto space = folded(std::move(mesh_slots.space));
        if (!space.empty()) {
            try {
                const auto& mesh = named_mesh(db, space);
                append_positions(model.bounds_vertices, mesh, scale);
                if (source_.shadow_bake && detail.baked && !mesh.triangles.empty()) model.caster = &mesh;
            } catch (const std::runtime_error& error) {
                scene_.warnings.insert(error.what());
            }
        }
        if (!second) model.animation = scene_.motion.load_textures(source_.textures, spec);
        model.detail = scene_.details.size();
        scene_.details.push_back(std::move(detail));
        return model;
    }

    // One GPU allocation per page, not per lit placement. Dynamic banners
    // already own their handles. Draw ranges stay valid across page boundaries.
    void flush() {
        if (indices_.empty()) return;
        render::MeshDesc desc;
        desc.vertices = vertices_;
        desc.indices = indices_;
        desc.debugName = "Course scenery";
        const auto handle = source_.renderer.createMesh(desc);
        if (!handle) throw std::runtime_error("Cannot upload scenery mesh");
        scene_.occlusion.mesh(handle, vertices_, indices_, true);
        for (; first_pending_ < scene_.objects.size(); ++first_pending_) {
            auto& draw = scene_.objects[first_pending_].draw;
            if (!draw.mesh) draw.mesh = handle;
        }
        vertices_.clear();
        indices_.clear();
    }

    static bool uses_vertex_light(const Batch& batch) {
        return batch.surface.base.lit && batch.surface.base.baseTexture;
    }

    void light_baked_level(std::span<const ModelPart> parts, const auto& world) {
        if (std::ranges::none_of(parts, [](const auto& part) { return uses_vertex_light(part.mesh); })) return;

        vec3 center{};
        float radius = 0;
        if (!scene_.active_lamps().empty()) {
            // G US 1013395a / EU 101338ba shades the whole transformed level.
            // 10048710 selects the cell and tests its lamps before visiting any vertices.
            SceneryBounds bounds;
            for (const auto& part : parts)
                for (const auto& vertex : part.mesh.vertices)
                    bounds.include(world(vertex.position));
            center = bounds.center();
            const auto extent = glm::dvec3(bounds.high) - glm::dvec3(center);
            radius = std::sqrt(float(glm::dot(extent, extent)));
        }
        scene_.light_model(light_, MeshLighting::Path::Static, parts.front().mesh.coefficients, center, radius);
    }

    void upload(Batch& batch, const glm::mat4& model, const glm::mat3& orientation, float scale,
                bool moving, float melt, vec3 normal_offset = {}, ModelPart* rigid = nullptr,
                bool level_lighting = false) {
        SceneryBounds bounds;
        for (const auto& v : batch.vertices) bounds.include(v.position);
        ScenePart part;
        part.center = bounds.center();
        part.radius = glm::length(bounds.high - part.center) * scale;
        auto& draw = part.draw;
        draw.model = model;
        draw.material = batch.surface.base;
        part.reflection = batch.surface.reflection;
        bool reuse = rigid && rigid->previous;
        if (uses_vertex_light(batch)) {
            if (!level_lighting) {
                const auto center = moving ? vec3(model[3]) : vec3(model * vec4(part.center, 1));
                const auto path = moving ? MeshLighting::Path::Moving : MeshLighting::Path::Static;
                scene_.light_model(light_, path, batch.coefficients, center, part.radius);
            }
            const bool contact_light = moving ? melt != 0 : melt > 0;
            const bool world_position = light_.positional() || contact_light;
            const auto shade = [&](vec3 p, vec3 normal) {
                const auto rgb = light_.sample(p, normal);
                if (!contact_light) return vertex_color(rgb);
                const float height = float(ride_surface_height(source_.grid, p.x, p.z));
                if (moving) {
                    // G 1000db50 calls 100485a0 without a terrain shadow lookup.
                    return fitted_live_color(rgb, p, height, [&](vec3 contact) {
                        return ground_light(contact, ride_surface_normal(source_.grid, contact.x, contact.z),
                                            scene_, scene_.lighting.ambient, 1.f);
                    });
                }
                // G 10048ce7: baked polygons blend before packing the light.
                return vertex_color(blend_mesh_ground(rgb, p, height, melt, [&](vec3 contact) {
                    return ground_light(contact, ride_surface_normal(source_.grid, contact.x, contact.z),
                                        scene_, scene_.lighting.ambient, source_.ground_shadows);
                }));
            };
            const bool offset_normals = normal_offset != vec3(0);
            for (auto& v : batch.vertices) {
                const vec3 p = world_position ? vec3(model * vec4(v.position, 1)) : vec3(0);
                const auto normal = offset_normals ? offset_emissive_normal(v.normal, normal_offset, orientation)
                                                  : orientation * v.normal;
                const auto color = shade(p, normal);
                reuse &= v.color == color;
                v.color = color;
            }
            draw.material.lit = false;
        }
        if (reuse) {
            const auto& last = scene_.objects[*rigid->previous].draw;
            draw.mesh = last.mesh;
            draw.firstIndex = last.firstIndex;
            draw.indexCount = last.indexCount;
        } else {
            // Bound both CPU expansion and GPU storage on user-authored courses.
            if (batch.vertices.size() > 6'000'000 - uploaded_vertices_ ||
                batch.indices.size() > 18'000'000 - uploaded_indices_)
                throw std::runtime_error("Course exceeds scenery geometry limit");
            uploaded_vertices_ += batch.vertices.size();
            uploaded_indices_ += batch.indices.size();
            draw.firstIndex = indices_.size();
            draw.indexCount = batch.indices.size();
            const auto start = std::uint32_t(vertices_.size());
            for (const auto index : batch.indices) indices_.push_back(start + index);
            vertices_.insert(vertices_.end(), batch.vertices.begin(), batch.vertices.end());
        }
        if (rigid) rigid->previous = scene_.objects.size();
        scene_.objects.push_back(part);
        if (vertices_.size() >= 65536 || indices_.size() >= 262144) flush();
    }

    vec3 hit_color(const Batch& batch, const glm::mat4* model, const render::Vertex& a,
                   const render::Vertex& b, const render::Vertex& c) const {
        if (batch.ray_paint) {
            const auto paint = painted_centroid(*batch.ray_paint, a.uv0, b.uv0, c.uv0);
            return paint * triangle_light(a.color, b.color, c.color);
        }
        // The unassigned SurRender material has no vertex prelight. Use
        // its fixed ambient/sun scales, not the camera's changing lamp list.
        const auto normal = a.normal + b.normal + c.normal;
        const auto n = mesh_unit_normal(model ? glm::mat3(*model) * normal : normal);
        const auto& light = scene_.lighting;
        const auto scale = batch.surface.base.lightScale;
        const float incidence = std::max(0.f, glm::dot(n, -light.sun.direction));
        return light.ambient * scale.x + light.sun.color * (scale.y * incidence);
    }

    template<bool Radiance>
    void cast_faces(const Batch& batch, const glm::mat4* model, std::vector<vec3>& out) {
        const auto world = [&](vec3 p) { return model ? vec3(*model * vec4(p, 1)) : p; };
        for (std::size_t i = 0; i < batch.indices.size(); i += 3) {
            const auto& a = batch.vertices[batch.indices[i]];
            const auto& b = batch.vertices[batch.indices[i + 1]];
            const auto& c = batch.vertices[batch.indices[i + 2]];
            if (!append_shadow_triangle(out, world(a.position), world(b.position), world(c.position))) continue;
            if constexpr (Radiance) {
                const auto color = hit_color(batch, model, a, b, c);
                scene_.shadow_radiance->push_back(glm::packUnorm4x8(vec4(color, 0)));
            }
        }
    }

    void cast_shadows(const Batch& batch, const glm::mat4* model = nullptr) {
        if (batch.surface.base.blend != render::BlendMode::Opaque) return;
        auto* out = scene_.shadow_batch(batch.indices.size());
        if (!out) return;
        if (scene_.shadow_radiance) cast_faces<true>(batch, model, *out);
        else cast_faces<false>(batch, model, *out);
    }

    Prototype load_shadow_marker(const std::string& name) {
        Prototype object;
        object.shadow_only = true;
        const auto definition = classes_.find(name + "_class");
        if (definition == classes_.end()) return object;
        const auto& spec = *definition->second.back();
        const bool camera = name == "camera";
        const auto trimesh = text(spec, camera ? "editor_trimesh_file" : "trimesh_file", "");
        const auto material_file = text(spec, camera ? "editor_material_file" : "material_file", "");
        if (trimesh.empty() || material_file.empty()) return object;

        // G 1004cdb0 and 10021650 attach a live editor mesh for starts and
        // cameras. Play hides it (1004d3e0 / 10021db0); the bake still uses LOD0.
        const auto config = read(trimesh);
        const auto materials = read(material_file);
        const auto& db = database(text(config, "hx_file"));
        const TrimeshSlots marker_meshes(config);
        const auto& mesh = named_mesh(db, folded(marker_meshes.models[marker_meshes.first_visual()]));
        if (mesh.triangles.empty() || mesh.texture_coordinates.size() != mesh.triangles.size() ||
            mesh.material_ids.size() != mesh.triangles.size())
            throw std::runtime_error("Incomplete render mesh: " + mesh.name);

        const MeshMaterials bindings(db, mesh, materials, BakedPatch::material_limit);
        std::vector<std::uint32_t> face_materials;
        face_materials.reserve(mesh.material_ids.size());
        for (const auto id : mesh.material_ids) face_materials.push_back(bindings.material_by_id.at(id));
        const auto corners = mesh_corners(mesh, face_materials);
        const Settings* material = nullptr;
        std::size_t surviving = 0;
        for (std::size_t i = 0; i < mesh.triangles.size(); ++i) {
            if (corners.indices[3 * i] == MeshCorners::discarded) continue;
            if (surviving++ == 0) material = bindings.entries[face_materials[i]];
        }
        if (!surviving) return object;
        if (material) {
            // Apply the live caster's shader test without loading any pixels.
            const auto type = folded(text(*material, "material_type", "normal"));
            if (type == "additive" || (type == "normal" && !environment_texture(*material).empty())) return object;
        }
        auto& model = object.models.emplace_back();
        model.keep_live_faces(mesh, corners, surviving);
        append_positions(model.live_vertices, mesh, vector3(config, "scale", vec3(.01f)));
        return object;
    }

    Prototype load_object(const std::string& name) {
        Prototype object;
        const bool alpha_weighted_mips = name.starts_with("tree_") ? source_.foliage_mips : source_.transparent_mips;
        for (const auto suffix : {"_class", "_mesh", "_2d_mesh", "_animated_mesh", "_light"}) {
            const auto key = name + suffix;
            const auto group = classes_.find(key);
            if (group == classes_.end()) continue;
            for (const auto* spec : group->second) {
                try {
                    if (key.ends_with("_light")) {
                        // US 100d69d9 / EU 100d6939 attaches Basic_Light without testing light_type.
                        if (!number(*spec, "light_on", 1)) continue;
                        if (const auto lamp = basic_light(*spec)) {
                            auto& placed = object.lamps.emplace_back(*lamp);
                            placed.halo = lamp_halo(*spec);
                        }
                    } else if (key.ends_with("_animated_mesh")) {
                        auto& clips = scene_.motion.banner_clips;
                        clips.emplace_back(source_.game, *spec);
                        object.banner = clips.size() - 1;
                    } else {
                        // Even a missing image must not move a later fence
                        // relative to the independently built collision mesh.
                        const bool animated = has_texture_animation(*spec);
                        if (animated) ++object.missing_animations;
                        const auto source = key.ends_with("_class") ? ModelSource::class_part :
                                            key.ends_with("_2d_mesh") ? ModelSource::billboard : ModelSource::mesh;
                        for (bool second : {false, true}) {
                            if (!find_setting(*spec, second ? "trimesh_file_2" : "trimesh_file")) continue;
                            // Only the primary mesh can have its texture replaced during playback.
                            object.models.push_back(load_mesh(*spec, second, source, alpha_weighted_mips && (second || !animated)));
                            if (object.models.back().animation) --object.missing_animations;
                        }
                    }
                } catch (const std::runtime_error& error) {
                    scene_.warnings.insert(key + ": " + error.what());
                }
            }
        }
        if (!classes_.contains(name + "_class") && object.models.empty() && object.lamps.empty() && !object.banner)
            scene_.warnings.insert("No scenery class for " + name);
        return object;
    }

    struct Placement {
        Prototype* object;
        const Settings& settings;
        vec3 position{};
        glm::mat3 orientation{1};
        float scale = 1;
        std::size_t first_lamp = 0, fence = 0;
    };

    void collect(std::vector<Placement>& placements, const std::string& name, const Settings& placement,
                 bool shadow_marker) {
        if (name == "fence") {
            if (number(placement, "safety_spline", 0) == 0) placements.push_back({nullptr, placement});
            return;
        }
        auto [it, inserted] = prototypes_.try_emplace(name);
        if (inserted) it->second = shadow_marker ? load_shadow_marker(name) : load_object(name);
        auto& object = it->second;
        if (object.models.empty() && object.lamps.empty() && !object.banner && !object.missing_animations) return;
        // G 100d38c0 / EU 100d3820 samples terrain at the shifted location.
        auto p = vector3(placement, "loc") + object_offset_;
        p.y = float(ride_surface_height(source_.grid, p.x, p.z));
        p += vector3(placement, "offset", vec3(0));
        // G 10021678 initializes the camera marker's parent with identity.
        const auto orientation = name == "camera" ? glm::mat3(1) : placement_basis(placement);
        const float scale = number(placement, "uniform_scale", 1);
        if (scale <= 0) throw std::runtime_error("Invalid uniform scale for " + name);
        placements.push_back({&object, placement, p, orientation, scale});
    }

    void place(const Placement& item, std::span<const float>& texture_phases) {
        auto& object = *item.object;
        const auto& placement = item.settings;
        auto p = item.position;
        const auto& orientation = item.orientation;
        const float scale = item.scale;
        auto model = glm::mat4(orientation);
        for (int i = 0; i < 3; ++i) model[i] *= scale;
        model[3] = vec4(p, 1);
        auto& motion = scene_.motion;
        if (object.banner) {
            const auto name = banner_textures_.lookup(placement);
            // A vacant slot uses the renderer default, not slot zero. The
            // independent Envi2 pass at G 10009bf8 still draws.
            const auto base = name.empty() ? render::TextureHandle{} : source_.textures.texture(name);
            const auto reflection = source_.textures.texture("testdata/envi2.tga");
            auto& clip = motion.banner_clips[*object.banner];
            auto part = clip.place(source_.renderer, scene_, model, base, reflection);
            scene_.instances.push_back({scene_.objects.size(), 1,
                                        SceneryCells({part.center - part.radius, part.center + part.radius})});
            auto& banner = motion.banners.emplace_back();
            banner.object = scene_.objects.size();
            banner.clip = *object.banner;
            scene_.objects.push_back(std::move(part));
        }
        if (object.models.empty()) return;
        const auto height = number(placement, "melt_height", 0);
        for (auto& mesh : object.models) {
            const auto& detail = scene_.details[mesh.detail];
            // A rigid placement can reuse an upload but still multiply its draw queue.
            if (mesh.ordered_draws > 262144 - ordered_draws_)
                throw std::runtime_error("Course exceeds scenery patch limit");
            ordered_draws_ += mesh.ordered_draws;
            const bool fit = mesh.fit && height != 0;
            const auto first = scene_.objects.size();
            const ModelPlacement transform(source_.grid, orientation, p, mesh.offset, scale, fit ? height : 0);
            const auto anchor = transform.origin;
            auto placement = model;
            placement[3] = vec4(anchor, 1);
            SceneryBounds box;
            if (mesh.bounds_vertices.empty()) box.include(anchor);
            for (const auto vertex : mesh.bounds_vertices)
                box.include(fit ? transform.world(vertex) : vec3(placement * vec4(vertex, 1)));
            if (!detail.baked && !mesh.bounds_vertices.empty()) {
                box.low -= .2f;
                box.high += .2f;
            }
            const auto sphere = detail.baked ? ScenerySphere{box.center(), 0} :
                                               live_scenery_sphere(mesh.first_box, anchor, scale);
            const auto base_parts = detail.levels.front().end;
            // Keep the ray scene on the original high-detail shape only.
            const bool shadows = scene_.shadow_triangles && !detail.billboard;
            // Fit in the placement frame for camera submission and
            // for live lighting that offsets the fitted local normals.
            const bool local_fit = detail.align_to_camera || mesh.normal_offset != vec3(0);
            const auto fit_part = [&](const Batch& from, Batch& to) {
                to.surface = from.surface;
                to.ray_paint = from.ray_paint;
                to.coefficients = from.coefficients;
                to.indices = from.indices;
                to.masks = from.masks;
                to.vertices.resize(from.vertices.size());
                for (std::size_t j = 0; j < to.vertices.size(); ++j) {
                    const auto& original = from.vertices[j];
                    to.vertices[j].position = local_fit ? transform.fitted(original.position)
                                                        : transform.world(original.position);
                    to.vertices[j].uv0 = original.uv0;
                }
                to.recalculate_normals();
            };
            auto level = detail.levels.begin();
            for (std::size_t i = 0, level_first = 0, level_end = 0; i < mesh.parts.size(); ++i) {
                if (i == level_end) {
                    level_first = i;
                    level_end = (level++)->end;
                    const auto parts = std::span(mesh.parts).subspan(i, level_end - i);
                    if (detail.baked)
                        light_baked_level(parts, [&](vec3 vertex) {
                            return fit ? transform.world(vertex) : vec3(placement * vec4(vertex, 1));
                        });
                    // Smooth shading joins the level's materials on the fitted shape.
                    if (fit && scene_.smooth_normals) {
                        fitted_.resize(std::max(fitted_.size(), parts.size()));
                        for (std::size_t j = 0; j < parts.size(); ++j) fit_part(parts[j].mesh, fitted_[j]);
                        smooth_normals(std::span(fitted_).first(parts.size()));
                    }
                }
                auto& local = mesh.parts[i];
                if (fit) {
                    auto& fitted = fitted_[scene_.smooth_normals ? i - level_first : 0];
                    if (!scene_.smooth_normals) fit_part(local.mesh, fitted);
                    if (local_fit) {
                        upload(fitted, placement, orientation, scale, true, height, mesh.normal_offset);
                        auto& part = scene_.objects.back();
                        part.center = detail.align_to_camera ? part.center * scale
                                                             : vec3(placement * vec4(part.center, 1));
                        if (shadows && i < base_parts) cast_shadows(fitted, &placement);
                    } else {
                        upload(fitted, glm::mat4(1), glm::mat3(1), 1, !detail.baked, height, {}, nullptr, detail.baked);
                        if (shadows && i < base_parts) cast_shadows(fitted);
                    }
                } else {
                    upload(local.mesh, placement, orientation, scale, !detail.baked, 0,
                           mesh.normal_offset, &local, detail.baked);
                    if (shadows && i < base_parts) cast_shadows(local.mesh, &placement);
                    auto& part = scene_.objects.back();
                    // Camera-oriented models keep a scaled local center until submission.
                    part.center = (detail.billboard || detail.align_to_camera) ? part.center * scale
                                                                             : vec3(placement * vec4(part.center, 1));
                }
            }
            scene_.instances.push_back({first, mesh.parts.size(), SceneryCells(box), mesh.detail,
                                        sphere.center, sphere.radius, scale});
            if (!object.lamps.empty()) scene_.lamp_carriers.push_back({box, item.first_lamp, object.lamps.size()});
            if (mesh.animation) {
                // G 1004cb41 targets the first material on LOD0.
                const float phase = texture_phases.front();
                texture_phases = texture_phases.subspan(1);
                motion.textures.push_back({first, *mesh.animation, phase, phase});
            }
        }
    }

    const Panel& panel(int id) {
        if (const auto loaded = panels_.find(id); loaded != panels_.end()) return loaded->second;
        const auto& spec = fence_meshes_.model(id);
        Panel result{};
        const auto config = read(text(spec, "trimesh_file"));
        const auto& db = database(text(config, "hx_file"));
        TrimeshSlots mesh_slots(config);
        const auto first = mesh_slots.first_visual();
        const auto name = folded(std::move(mesh_slots.models[first]));
        const auto& mesh = named_mesh(db, name);
        const auto scale = vector3(config, "scale", vec3(.01f));
        append_positions(result.visual, mesh, scale);
        result.dimensions = fence_panel(spec, result.visual);
        result.gradient_blend_height = number(spec, "gradient_blend_height", 0);
        result.faces = mesh.triangles.size();
        if (const auto light = fence_lights_.find(id); light != fence_lights_.end() && light->second)
            result.light = &*light->second;
        const auto space = folded(std::move(mesh_slots.space));
        if (!space.empty()) {
            const auto& collision = named_mesh(db, space);
            append_positions(result.space, collision, scale);
            result.space_faces = collision.triangles;
        }
        // G 1001affe gives the combined level default Coeff_Info, not the panel's authored values.
        // Transparent spacers still count towards the group and its bounds.
        if (id != 99)
            result.batches = geometry(db, mesh, read(text(spec, "material_file")), number(spec, "two_sided", 0) != 0,
                                      result.visual, true, {}, source_.transparent_mips);
        return panels_.emplace(id, std::move(result)).first->second;
    }

    void prepare_placements(std::span<Placement> placements, std::vector<FencePlacement>& fences,
                            std::vector<float>& texture_phases) {
        // Walk the object stream once for placement randomness. Lighting, the
        // optional shadow bake, and drawing all consume the same panel poses.
        std::uint32_t random = source_.placement_seed;
        for (auto& item : placements) {
            if (const auto* object = item.object) {
                item.first_lamp = scene_.lamps.size();
                for (const auto& local : object->lamps) {
                    auto& lamp = scene_.lamps.emplace_back(local);
                    // G 100d68d0 and 1000e057: scale and rotate each local
                    // offset, independently for the point light and its bulb.
                    lamp.light.position = item.position + item.orientation * (local.light.position * item.scale);
                    lamp.halo.position = item.position + item.orientation * (local.halo.position * item.scale);
                }
                for (const auto& model : object->models)
                    if (model.animation)
                        texture_phases.push_back(scene_.motion.texture_clips[*model.animation].sequence.start(random));
                for (unsigned i = 0; i < object->missing_animations; ++i) career_random(random);
                continue;
            }

            item.fence = fences.size();
            auto& fence = fences.emplace_back(FencePlacement{
                FenceLayout(item.settings, source_.grid, object_offset_), {}});
            auto& layout = fence.layout;
            while (layout.more()) {
                const int requested = layout.index();
                const auto id = fence_meshes_.resolve(requested);
                if (!id || *id != requested)
                    scene_.warnings.insert("Missing Fence_Mesh index " + std::to_string(requested));
                if (!id) break;
                const auto& piece = panel(*id);
                if (!layout.place(piece.dimensions, random)) break;
                for (const auto& batch : piece.batches) {
                    // Tiny widths can amplify even a small input into unbounded GPU geometry.
                    if (batch.indices.size() > 4'000'000 - fence_vertices_)
                        throw std::runtime_error("Course exceeds fence geometry limit");
                    fence_vertices_ += batch.indices.size();
                }
                fence.pieces.push_back({*id, &piece, layout.pose()});
                if (!piece.light) continue;
                const auto& local = *piece.light;
                const auto position = layout.attachment_position(local.light.position);
                if (!position) continue;
                auto& lamp = scene_.lamps.emplace_back(local);
                lamp.light.position = *position;
                // G 1001d8a3 binds the separate halo, but Fence2's visibility
                // callback (1001de00) never registers it as a dazzle source.
                if (local.halo.glow.scale.x && local.halo.glow.scale.y)
                    lamp.halo.position = *layout.attachment_position(local.halo.position);
            }
        }
    }

    void fence(const FencePlacement& placement, BakePass* bake = nullptr) {
        const auto& layout = placement.layout;
        // Reuse each panel batch's storage across group boundaries and
        // retain its first occurrence within each depth-write partition.
        std::map<std::pair<int, std::size_t>, Batch> chunks;
        std::vector<Batch*> order;
        FenceGroupBounds group;
        float melt = 0;
        const auto flush = [&] {
            if (bake) {
                bake->cast(*source_.shadow_bake, group.bounds.center());
                group = {};
                return;
            }
            const auto first = scene_.objects.size();
            // G 1001b1f0 partitions the finished patches stably on shader
            // mask 0x8 (depth write), not on whether they use blending.
            for (const bool depth_write : {true, false}) {
                for (auto* chunk : order) {
                    if (chunk->surface.base.depthWrite != depth_write) continue;
                    if (!scene_.smooth_normals) chunk->recalculate_normals();
                    upload(*chunk, glm::mat4(1), glm::mat3(1), 1, false, melt);
                    if (scene_.shadow_triangles) cast_shadows(*chunk);
                    chunk->vertices.clear();
                    chunk->indices.clear();
                }
            }
            order.clear();
            melt = 0;
            if (scene_.objects.size() != first)
                scene_.instances.push_back({first, scene_.objects.size() - first, SceneryCells(group.bounds)});
            group = {};
        };
        // Smooth shading joins every panel of the fence, so shape them all first.
        std::vector<Batch> joined;
        if (!bake && scene_.smooth_normals) {
            for (const auto& placed : placement.pieces)
                for (const auto& batch : placed.panel->batches) {
                    auto& out = joined.emplace_back(batch);
                    for (auto& vertex : out.vertices) vertex.position = layout.transform(vertex.position, placed.pose);
                    out.recalculate_normals(); // Cut-outs keep these.
                }
            smooth_normals(joined);
        }
        std::size_t next_joined = 0;
        for (const auto& placed : placement.pieces) {
            const auto& piece = *placed.panel;
            const auto transform = [&](vec3 p) { return layout.transform(p, placed.pose); };
            if (group.full()) flush();
            SceneryBounds visual, space;
            if (bake) bake->count_vertices(piece.visual.size());
            for (auto p : piece.visual) visual.include(transform(p));
            if (bake) {
                // G 1001d967 builds a polygon model per group. Space
                // vertices first make a round trip through panel space.
                const auto start = bake->points.size();
                bake->add(piece.space, piece.space_faces, space, transform);
                const auto center = group.append(visual, space, piece.faces);
                for (auto& p : std::span(bake->points).subspan(start)) p = (p - center) + center;
                continue;
            }
            for (auto p : piece.space) space.include(transform(p));
            group.append(visual, space, piece.faces);
            // G 1001aa3d: the whole group shares the largest positive
            // terrain blend height, including panels with no draw batch.
            melt = std::max(melt, piece.gradient_blend_height);
            for (std::size_t i = 0; i < piece.batches.size(); ++i) {
                const auto& batch = piece.batches[i];
                auto& chunk = chunks[{placed.id, i}];
                if (chunk.vertices.empty()) {
                    order.push_back(&chunk);
                    chunk.surface = batch.surface;
                    chunk.ray_paint = batch.ray_paint;
                    chunk.coefficients = batch.coefficients;
                }
                const auto start = std::uint32_t(chunk.vertices.size());
                if (scene_.smooth_normals) {
                    const auto& shaped = joined[next_joined++];
                    for (const auto index : shaped.indices) chunk.indices.push_back(start + index);
                    chunk.vertices.insert(chunk.vertices.end(), shaped.vertices.begin(), shaped.vertices.end());
                    continue;
                }
                for (const auto index : batch.indices) chunk.indices.push_back(start + index);
                for (const auto& vertex : batch.vertices) {
                    auto& out = chunk.vertices.emplace_back();
                    out.position = transform(vertex.position);
                    out.uv0 = vertex.uv0;
                }
            }
        }
        if (group.visual_faces) flush();
    }

    void bake_objects(std::span<const Placement> placements, std::span<const FencePlacement> fences) {
        BakePass bake;
        for (const auto& item : placements) {
            if (!item.object) {
                fence(fences[item.fence], &bake);
                continue;
            }
            if (item.object->models.empty()) continue;
            const auto height = number(item.settings, "melt_height", 0);
            for (const auto& mesh : item.object->models) {
                if (!mesh.caster) continue;
                const ModelPlacement transform(source_.grid, item.orientation, item.position,
                                               mesh.offset, item.scale, mesh.fit ? height : 0);
                const auto world = [&](vec3 p) { return transform.world(p); };
                SceneryBounds bounds;
                if (mesh.live_vertices.empty()) {
                    // G 1004b0ce: polygon models use space faces only.
                    const auto all = std::span(mesh.bounds_vertices);
                    const auto count = mesh.caster->positions.size();
                    const auto visual = all.first(all.size() - count);
                    bake.count_vertices(visual.size());
                    for (const auto p : visual) bounds.include(world(p));
                    bake.add(all.last(count), mesh.caster->triangles, bounds, world);
                    bake.cast(*source_.shadow_bake, bounds.center());
                } else {
                    // G 1004b290: Basic_Mesh uses Get_Sr_Model(0), not
                    // the space model or a camera-facing billboard pose.
                    const auto faces = mesh.live_faces.empty() ? std::span(mesh.caster->triangles)
                                                               : std::span(mesh.live_faces);
                    bake.add(mesh.live_vertices, faces, bounds, world);
                    bake.cast(*source_.shadow_bake, std::nullopt);
                }
            }
        }
    }

public:
    Scenery(const CourseSource& source, CourseScene& scene) : source_(source), scene_(scene) {}

    Settings build() {
        const auto shared = read("data/general/object_classes.txt");
        const auto weather = read("data/general/" + source_.weather + "/object_classes.txt");
        index(shared);
        index(weather);
        PlacementMask mask;
        mask.configure(shared);
        mask.configure(weather);
        mask.configure(source_.level);
        auto objects = read(source_.directory + "object_data.txt");
        std::vector<Placement> placements;
        for (const auto& entry : objects) {
            const auto name = folded(entry.name);
            try {
                const bool shadow_marker = name == "player_start_location" || name == "camera";
                if (shadow_marker ? source_.shadow_bake != nullptr : mask.includes(name, entry.children))
                    collect(placements, name, entry.children, shadow_marker);
            } catch (const std::runtime_error& error) {
                scene_.warnings.insert(entry.name + ": " + error.what());
            }
        }
        std::vector<FencePlacement> fences;
        std::vector<float> texture_phases;
        prepare_placements(placements, fences, texture_phases);
        // Lighting needs the complete lamp registry, even for models placed
        // before the first streetlight in Object_Data.
        if (!scene_.active_lamps().empty()) {
            std::vector<LampGrid::Lamp> lights;
            lights.reserve(scene_.lamps.size());
            for (const auto& lamp : scene_.lamps)
                lights.push_back({lamp.light.position.x, lamp.light.position.z, lamp.light.range});
            scene_.lamp_grid = LampGrid(lights);
        }
        // Terrain contact lighting in upload() already samples this map.
        if (source_.shadow_bake) bake_objects(placements, fences);
        std::span<const float> phases(texture_phases);
        for (const auto& item : placements) {
            if (!item.object) fence(fences[item.fence]);
            else if (!item.object->shadow_only) place(item, phases);
        }
        flush();
        return objects;
    }
};
} // namespace

Settings build_scenery(const CourseSource& source, CourseScene& scene) {
    return Scenery(source, scene).build();
}
} // namespace boarder
