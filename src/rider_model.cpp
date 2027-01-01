#include "rider_model.hpp"
#include "world.hpp"
#include "board_config.hpp"
#include "board_snow_map.hpp"
#include "ground_draw.hpp"
#include "live_ride.hpp"
#include "media_reader.hpp"
#include "rider_coating.hpp"
#include "rider_detail.hpp"
#include "rider_faces.hpp"
#include "mesh_materials.hpp"
#include "pose.hpp"
#include "remote_rider.hpp"
#include "replay_transform.hpp"
#include "review_actor.hpp"
#include "surrender/hx.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <optional>
#include <stdexcept>
#include <tuple>

namespace boarder {
namespace {
using glm::dvec3;
using glm::vec3;
using glm::vec4;

// A skinned position is already in skeleton space. Rotate the entire pose,
// including its foot frame, once before applying the caller's world transform.
const glm::mat4 skeleton_axes{vec4(1, 0, 0, 0), vec4(0, 0, 1, 0), vec4(0, -1, 0, 0), vec4(0, 0, 0, 1)};

bool fits_vertex(const dvec3& p) {
    return glm::all(glm::lessThanEqual(glm::abs(p), dvec3(std::numeric_limits<float>::max())));
}

glm::mat4 board_matrix(const RiderPose& pose) {
    for (unsigned i = 0; i < 4; ++i)
        if (!fits_vertex(dvec3(pose.board[i]))) throw std::runtime_error("Board transform outside renderer range");
    return glm::mat4(pose.board);
}

glm::mat4 board_matrix(const BoardFrame& board) {
    const auto& r = board.rotation;
    return {{r[0], r[3], r[6], 0}, {r[1], r[4], r[7], 0}, {r[2], r[5], r[8], 0}, {board.position, 1}};
}

template<class T, class Supported>
bool supported_blend(const ReplayBlend<T>& blend, const Supported& supported) {
    return (blend.second_weight == 1.f || supported(blend.first)) &&
           (blend.second_weight == 0.f || supported(blend.second));
}

bool grounded_animation(const ReplayAnimation& animation) {
    // Only the known riding, landing and standing/start-push clips support
    // clearance. A v5 contact byte alone cannot distinguish a slide on the
    // deck from a body hit; the captured review has the same limitation.
    const auto grounded_clip = [](ReplayClip clip) {
        const auto handle = clip.handle();
        return handle.starts_with("canting_") || handle.starts_with("landing") ||
               handle == "stance_simple" || handle == "start_push";
    };
    return supported_blend(animation.pose, [&](const auto& pair) {
        return supported_blend(pair, grounded_clip);
    });
}

bool replay_clearance_contact(const Trajectory& path, ReplayPair pair, const PoseSampler& rig, const glm::mat4& model) {
    const auto points = std::span(path.points);
    // Reviews can redirect a secondary with a signed extrapolation weight.
    // Local +Y points down; only an upright body is a clearance candidate.
    constexpr float upright = .5f;
    if (path.no_contact.size() != points.size() || pair.next >= points.size() ||
        pair.current > pair.next || pair.next - pair.current > 1 ||
        !(pair.fraction >= 0.f && pair.fraction <= 1.f) || !(model[1].y > upright))
        return false;
    const auto valid = [&](std::size_t index) {
        const auto p = points[index];
        return playable_replay_position(p) && (p.x != 0.f || p.y != 0.f || p.z != 0.f);
    };
    const auto grounded = [&](std::size_t index) {
        return path.no_contact[index] == 0 && valid(index) && path.orientations[index][1].y > upright &&
               grounded_animation(rig.recorded_animation(index));
    };
    if (!grounded(pair.current) || (pair.next != pair.current && !grounded(pair.next))) return false;

    // No recovery marker is stored. Reject even sustained movement above the
    // camera's one-metre discontinuity threshold: clearance need not infer why
    // the deck moved that far. At exact named ticks guard both sides of a cut.
    const auto continuous = [&](std::size_t first) {
        const auto a = points[first], b = points[first + 1];
        const glm::vec3 delta{b.x - a.x, b.y - a.y, b.z - a.z};
        return glm::dot(delta, delta) <= 1.f;
    };
    return (pair.current == 0 || (valid(pair.current - 1) && continuous(pair.current - 1))) &&
           (pair.next == pair.current || continuous(pair.current)) &&
           (pair.next + 1 == points.size() || (valid(pair.next + 1) && continuous(pair.next)));
}

struct Geometry {
    std::vector<render::Vertex> vertices;
    RiderFaces faces;
    std::vector<std::uint32_t> baked_colors;

    // An opaque replay clone uses player lighting, even for an AI rider
    // whose live model used baked colors. Preserve just its source RGB.
    void keep_baked_colors() {
        if (!baked_colors.empty()) return;
        baked_colors.reserve(faces.normals.size());
        for (const auto& vertex : std::span(vertices).first(faces.normals.size()))
            baked_colors.push_back(vertex.color);
    }

    bool restore_baked_colors() {
        if (baked_colors.empty()) return false;
        for (std::size_t i = 0; i < vertices.size(); ++i) vertices[i].color = baked_colors[faces.source_vertex[i]];
        baked_colors.clear();
        return true;
    }

    void deform(std::span<const dvec3> positions, bool reflected) {
        if (positions.size() != faces.normals.size()) throw std::runtime_error("Rider pose vertex count mismatch");
        if (!std::ranges::all_of(positions, fits_vertex))
            throw std::runtime_error("Rider or board vertex outside renderer range");
        faces.update(positions, reflected);
        for (std::size_t i = 0; i < vertices.size(); ++i) {
            const auto index = faces.source_vertex[i];
            vertices[i].position = vec3(positions[index]);
            vertices[i].normal = vec3(faces.normals[index]);
        }
    }
};

std::uint8_t snow_coat_byte(float amount) {
    return static_cast<std::uint8_t>(std::clamp(amount / BoardSnowMap::max_amount, 0.f, 1.f) * 255.f + .5f);
}

// One mesh upload and one contiguous draw range per material. On course
// even a rigid board has changing vertex colors.
class ModelMesh {
    render::IRenderer& renderer_;
    render::MeshHandle handle_ = 0;
    struct Group : render::DrawItem {
        ReflectionPass reflection;
    };
    std::vector<Group> draws_;
    struct SnowTexture {
        render::TextureHandle handle = 0;
        std::array<std::uint8_t, 4 * BoardSnowMap::width * BoardSnowMap::height> rgba{};

        SnowTexture() {
            for (std::size_t i = 3; i < rgba.size(); i += 4) rgba[i] = 255;
        }

        bool pack(const BoardSnowMap& map) {
            bool changed = false;
            std::size_t i = 0;
            for (const auto& cell : map.cells) {
                const auto top = snow_coat_byte(cell.x);
                const auto sole = snow_coat_byte(cell.y);
                changed |= rgba[i] != top || rgba[i + 1] != sole;
                rgba[i] = top;
                rgba[i + 1] = sole;
                i += 4;
            }
            return changed;
        }
    };
    std::unique_ptr<SnowTexture> snow_texture_;
    render::TextureHandle rest_texture_ = 0; // rider skins: rest position per vertex

    void bind_snow_coat(render::TextureHandle texture, glm::vec2 half_extent) {
        for (auto& draw : draws_) {
            draw.material.snowField = texture;
            draw.material.snowCoatHalfExtent = half_extent;
        }
    }

public:
    explicit ModelMesh(render::IRenderer& renderer) : renderer_(renderer) {}
    ModelMesh(const ModelMesh&) = delete;
    ModelMesh& operator=(const ModelMesh&) = delete;
    ~ModelMesh() {
        if (renderer_.deviceLost()) return;
        if (snow_texture_ && snow_texture_->handle) renderer_.destroyTexture(snow_texture_->handle);
        if (rest_texture_) renderer_.destroyTexture(rest_texture_);
        if (handle_) renderer_.destroyMesh(handle_);
    }

    void load_rest(std::span<const std::uint8_t> texels, const std::string& name) {
        rest_texture_ = renderer_.createTexture({
            .width = static_cast<std::uint32_t>(texels.size() / 4), .height = 1,
            .filter = render::Filter::Linear, .wrapU = render::Wrap::Clamp, .wrapV = render::Wrap::Clamp,
            .generateMips = false, .pixels = texels, .debugName = name,
        });
        if (!rest_texture_) throw std::runtime_error("Cannot upload rider rest pose: " + name);
    }

    void set_rider_snow(bool clinging) {
        for (auto& draw : draws_) {
            draw.material.riderSnow = clinging;
            draw.material.snowField = clinging ? rest_texture_ : 0;
        }
    }

    void load(const surrender::Database& database, const surrender::Mesh& mesh, const Settings& materials,
              TextureLibrary& textures, Geometry& geometry, bool prelit) {
        const MeshMaterials bindings(database, mesh, materials, 64);

        std::map<std::uint32_t, std::vector<std::size_t>> faces;
        for (std::size_t i = 0; i < mesh.triangles.size(); ++i) {
            faces[mesh.material_ids[i]].push_back(i);
        }
        auto& surface = geometry.faces;
        surface.normals.resize(mesh.positions.size());
        // Keep source vertices in their original order for G's 256-vertex
        // light batches. UV seams append duplicates after the source stream.
        geometry.vertices.resize(mesh.positions.size());
        constexpr auto unused = std::numeric_limits<std::uint32_t>::max();
        surface.source_vertex.resize(mesh.positions.size(), unused);
        surface.indices.reserve(mesh.triangles.size() * 3);
        // HX UVs belong to corners, not positions. Split a vertex only when
        // its coordinates actually differ, without disturbing SKN indexing.
        std::map<std::tuple<std::uint32_t, float, float>, std::uint32_t> corners;
        for (const auto& [id, group] : faces) {
            const auto material = mesh_surface(textures, bindings.find(id), true);
            auto& draw = draws_.emplace_back();
            draw.material = material.base;
            if (prelit) draw.material.lit = false;
            draw.reflection = material.reflection;
            draw.firstIndex = static_cast<std::uint32_t>(surface.indices.size());
            draw.indexCount = static_cast<std::uint32_t>(group.size() * 3);
            for (const auto face : group) {
                const auto& uv = mesh.texture_coordinates[face];
                for (unsigned j = 0; j < 3; ++j) {
                    const auto index = mesh.triangles[face][j];
                    const auto key = std::tuple(index, uv[2*j], uv[2*j + 1]);
                    const auto [corner, inserted] = corners.try_emplace(key, index);
                    if (inserted) {
                        if (surface.source_vertex[index] != unused) {
                            corner->second = geometry.vertices.size();
                            surface.source_vertex.push_back(index);
                            geometry.vertices.emplace_back();
                        }
                        surface.source_vertex[index] = index;
                        geometry.vertices[corner->second].uv0 = {uv[2*j], -uv[2*j + 1]};
                    }
                    surface.indices.push_back(corner->second);
                }
            }
        }
        // Even unused source positions count toward a batch's bounds.
        for (unsigned i = 0; i < mesh.positions.size(); ++i)
            if (surface.source_vertex[i] == unused) surface.source_vertex[i] = i;
    }

    SceneryBounds opaque_bounds(const Geometry& geometry) const {
        SceneryBounds bounds;
        for (const auto& draw : draws_) {
            if (draw.material.blend != render::BlendMode::Opaque && draw.material.blend != render::BlendMode::AlphaTest)
                continue;
            for (const auto index : std::span(geometry.faces.indices).subspan(draw.firstIndex, draw.indexCount))
                bounds.include(geometry.vertices[index].position);
        }
        return bounds;
    }

    void upload(const Geometry& geometry, bool dynamic, const std::string& name) {
        handle_ = renderer_.createMesh({.vertices = geometry.vertices, .indices = geometry.faces.indices,
                                        .dynamic = dynamic, .debugName = name});
        if (!handle_) throw std::runtime_error("Cannot upload mesh: " + name);
    }

    void update(const Geometry& geometry) {
        if (!handle_) upload(geometry, true, "Rider skin");
        else renderer_.updateMesh(handle_, geometry.vertices, geometry.faces.indices);
    }
    void clear_snow_coat() {
        if (snow_texture_) bind_snow_coat(0, glm::vec2(0.f));
    }

    void set_snow_coat(const BoardSnowMap& map, glm::vec2 half_extent) {
        if (snow_coat_byte(map.amount()) == 0) {
            clear_snow_coat();
            return;
        }
        if (!snow_texture_) snow_texture_ = std::make_unique<SnowTexture>();
        auto& texture = *snow_texture_;
        const bool changed = texture.pack(map);
        if (!texture.handle) {
            texture.handle = renderer_.createTexture({
                .width = BoardSnowMap::width, .height = BoardSnowMap::height,
                .filter = render::Filter::Linear, .wrapU = render::Wrap::Clamp, .wrapV = render::Wrap::Clamp,
                .generateMips = false, .pixels = texture.rgba, .debugName = "Board snow coating", .streaming = true,
            });
            if (!texture.handle) throw std::runtime_error("Cannot upload board snow coating");
        } else if (changed) {
            renderer_.updateTexture(texture.handle, texture.rgba);
        }
        bind_snow_coat(texture.handle, half_extent);
    }

    void set_ghost_color(glm::vec4 color) {
        clear_snow_coat();
        for (auto& draw : draws_) {
            draw.material.color = color;
            draw.material.blend = render::BlendMode::AlphaBlend;
            draw.material.depthWrite = false;
        }
    }
    void draw(const glm::mat4& model, const Geometry& geometry, LightOcclusion* occlusion,
              std::optional<float> opacity_scale = {}) {
        SceneryBounds bounds;
        if (occlusion) {
            occlusion->mesh(handle_, geometry.vertices, geometry.faces.indices, true);
            for (const auto& vertex : geometry.vertices)
                bounds.include(glm::vec3(model * glm::vec4(vertex.position, 1)));
        }
        for (auto& draw : draws_) {
            draw.mesh = handle_;
            draw.model = model;
            const float opacity = opacity_scale.value_or(1.f);
            const bool hide_coat = opacity_scale &&
                                   (draw.material.snowCoatHalfExtent.x > 0.f || draw.material.riderSnow);
            if (opacity == 1.f && !hide_coat) renderer_.draw(draw);
            else {
                render::DrawItem faded = draw;
                faded.material.color.a *= opacity;
                if (hide_coat) {
                    faded.material.snowField = 0;
                    faded.material.snowCoatHalfExtent = glm::vec2(0.f);
                    faded.material.riderSnow = false;
                }
                renderer_.draw(faded);
            }
            if (occlusion) occlusion->submit(draw, bounds.center(), glm::length(bounds.high - bounds.center()));
            if (draw.reflection.texture) draw.reflection.submit(renderer_, draw, opacity);
        }
    }
};
} // namespace

struct RiderModel::Data {
    std::optional<PoseSampler> sampler;
    struct Body {
        ModelMesh mesh;
        Geometry skin;
        unsigned slot;
        std::optional<CoatSkin> snow; // course riders only, never ghosts
        // What the skin's vertex amounts were last written from.
        std::array<std::uint8_t, body_parts * coat_sides> covered{};
        bool covered_mirrored = false;

        Body(render::IRenderer& renderer, unsigned authored_slot) : mesh(renderer), slot(authored_slot) {}
    };
    std::array<std::optional<Body>, 5> bodies;
    std::array<std::uint8_t, body_parts * coat_sides> snow_bytes{}; // the coat to show, all zero when clean
    bool mirrored = false;
    RiderDetail detail;
    std::optional<unsigned> active;
    ModelMesh board;
    Geometry deck;
    MeshLighting light;
    MeshCoefficients deck_coefficients;
    glm::mat4 placement{1}, attachment;
    glm::mat4 axes = skeleton_axes;
    std::optional<glm::mat4> remote_deck_world;
    const CourseScene* clearance_scene = nullptr;
    float powder_settle = 0;
    struct DeckBounds {
        vec3 center;
        glm::vec2 half_extent;
    };
    std::optional<DeckBounds> opaque_deck;
    bool course_pose_ready = false;
    struct Clearance {
        const GroundDraw* ground = nullptr;
        std::uint64_t revision = 0;
        vec3 eye{0.f};
        bool operator==(const Clearance&) const = default;
    };
    struct DrawPose {
        glm::mat4 body, board;
    };
    struct PendingDraw {
        DrawPose pose;
        Clearance clearance;
    };
    std::optional<PendingDraw> pending_draw;
    double preview_time = -1;
    std::size_t preview_replay_count = 0;
    std::optional<RecordedPreviewPose> preview_recorded_pose;
    struct PreparedReplay {
        const PoseSampler* rig;
        ReplayPair pair;
    };
    std::optional<PreparedReplay> replay_pose;
    const bool on_course;
    const bool live_light;
    const bool review_light = false;
    const bool ghost = false;
    float longitudinal_offset;
    glm::vec2 board_half_extent;

    void place(const RiderPose& pose) {
        attachment = board_matrix(pose);
        if (!on_course) return;
        axes = skeleton_to_recording(pose.flip_z);
        if (pose.flip_z) attachment = reversed_attachment(attachment, longitudinal_offset);
    }

    template<class Animation>
    Data(const Installation& game, render::IRenderer& renderer, TextureLibrary& textures,
         std::string_view player_config, Animation animation, std::string_view board_config,
         const CourseScene* scene, float opacity)
        : sampler(std::in_place, game, player_config, std::move(animation)), board(renderer),
          on_course(scene != nullptr), live_light(scene && scene->player_lit && opacity == 1.f), ghost(opacity != 1.f) {
        // Fresh DAT actors have no initial stance field (G 10085b53).
        load(game, renderer, textures, {game, board_config}, *sampler, false, scene);
    }

    Data(const CourseSource& source, const CourseScene& scene, const PoseSampler& rig,
         const BoardConfig& board_config, bool turn_deck, RiderLightOverride light_override)
        : board(source.renderer), on_course(true),
          live_light(scene.player_lit && light_override == RiderLightOverride::none), review_light(scene.player_lit) {
        load(source.game, source.renderer, source.textures, board_config, rig, turn_deck, &scene);
    }

    void load(const Installation& game, render::IRenderer& renderer, TextureLibrary& textures,
              const BoardConfig& board_config, const PoseSampler& rig, bool turn_deck, const CourseScene* scene) {
        longitudinal_offset = float(rig.board_offset().z);
        const auto& clothing = block(rig.mesh_settings(), "mat_list");
        const auto skins = rig.skins();
        // Preserve registration order even if a later level returns to an
        // earlier file. All stock levels of one rider share a single HX.
        std::array<std::optional<surrender::Database>, 5> models;
        const bool bake_light = scene && !live_light;
        std::vector<dvec3> bind_positions;
        const bool coatable = scene && !ghost;
        std::string skin_file, skin_bytes;
        media::Skin weights;
        for (unsigned i = 0; i < skins.size(); ++i) {
            const auto& source = skins[i];
            auto& file = models[std::ranges::find(skins, source.mesh_file, &RiderSkin::mesh_file) - skins.begin()];
            if (!file) file.emplace(surrender::load_hx(game.require(source.mesh_file)));
            const auto& mesh = rider_mesh(*file, source.mesh_name);
            if (source.vertices != mesh.positions.size())
                throw std::runtime_error("HX/SKN vertex count mismatch: " + mesh.name);
            auto& body = bodies[i].emplace(renderer, source.slot);
            body.mesh.load(*file, mesh, clothing, textures, body.skin, on_course);
            if (on_course) detail.add(mesh, rig.uniform_scale(), source.pixels);
            if (!bake_light && !coatable) continue;
            const double scale = rig.uniform_scale();
            bind_positions.resize(mesh.positions.size());
            std::ranges::transform(mesh.positions, bind_positions.begin(), [scale](const auto& p) {
                return dvec3(p[0], p[1], p[2]) * scale;
            });
            if (scene->smooth_normals) body.skin.faces.smooth(bind_positions);
            body.skin.deform(bind_positions, false);
            if (coatable) {
                if (source.skin_file != skin_file) {
                    skin_file = source.skin_file;
                    skin_bytes = media::media_bytes(game.require(skin_file));
                    weights = media::read_skn(skin_bytes);
                }
                body.snow.emplace(bind_positions, body.skin.faces.normals, weights, source.skin_name);
                body.mesh.load_rest(body.snow->rest_texels(), "Rider rest pose");
                for (std::size_t v = 0; v < body.skin.vertices.size(); ++v)
                    body.skin.vertices[v].uv1 = {float(body.skin.faces.source_vertex[v]), 0.f};
            }
            // G 1008daf0 lights all registered skins before animating
            // them. The original applies the skin axes at registration.
            if (bake_light) shade(*scene, body.skin, {}, glm::mat3(skeleton_to_recording(false)), {}, false);
        }
        const BoardAsset asset(game, board_config);
        const auto& mesh = asset.mesh();
        deck_coefficients = mesh_coefficients(asset.triangle, asset.slot.index);
        auto geometry = rig.board_geometry(mesh, asset.triangle, board_config.placement, ModelAxes(game));
        board_half_extent = geometry.half_extent;
        board.load(asset.database, mesh, asset.materials, textures, deck, on_course);
        if (bake_light) {
            deck.deform(geometry.vertices, false);
            shade(*scene, deck, {}, glm::mat3(1), deck_coefficients, false);
        }
        if (turn_deck) geometry.turn_for_goofy();
        // The late Goofy turn moves the mesh but retains its baked colors.
        if (!bake_light || turn_deck) deck.deform(geometry.vertices, false);
        if (on_course && !ghost) {
            const auto bounds = board.opaque_bounds(deck);
            if (bounds.high.x > bounds.low.x && bounds.high.z > bounds.low.z) {
                const glm::vec3 half = (bounds.high - bounds.low) * .5f;
                opaque_deck = DeckBounds{bounds.center(), {half.x, half.z}};
            }
        }
        board.upload(deck, live_light || review_light, mesh.name);
        if (!on_course) deck = {};
    }

    void set_snow(const RiderCoat* coat) {
        std::array<std::uint8_t, body_parts * coat_sides> bytes{};
        if (coat)
            for (unsigned part = 0; part < body_parts; ++part)
                for (unsigned side = 0; side < coat_sides; ++side)
                    bytes[part * coat_sides + side] = std::uint8_t((*coat)[part][side] * 255.f + .5f);
        if (bytes == snow_bytes) return;
        snow_bytes = bytes;
        // scene.frag draws nothing below 0.02.
        const bool clinging = std::ranges::max(bytes) > 5;
        for (auto& body : bodies)
            if (body && body->snow) body->mesh.set_rider_snow(clinging);
        replay_pose.reset(); // a held pose uploads its skin again
    }

    // Write each vertex's snow amount before the skin is uploaded.
    void cover(Body& body) {
        if (!body.snow || std::ranges::max(snow_bytes) == 0 ||
            (body.covered == snow_bytes && body.covered_mirrored == mirrored))
            return;
        RiderCoat coat;
        for (unsigned part = 0; part < body_parts; ++part)
            for (unsigned side = 0; side < coat_sides; ++side)
                coat[part][side] = snow_bytes[part * coat_sides + side] / 255.f;
        auto& skin = body.skin;
        const auto count = skin.faces.normals.size();
        for (std::size_t v = 0; v < count; ++v) skin.vertices[v].uv1.y = body.snow->amount(coat, v, mirrored);
        for (std::size_t v = count; v < skin.vertices.size(); ++v)
            skin.vertices[v].uv1.y = skin.vertices[skin.faces.source_vertex[v]].uv1.y;
        body.covered = snow_bytes;
        body.covered_mirrored = mirrored;
    }

    void deform_skin(const RiderPose& pose, std::optional<unsigned> level) {
        active = level;
        mirrored = on_course && pose.flip_z;
        if (active) bodies[*active]->skin.deform(pose.positions, on_course && pose.flip_z);
    }

    void update(const RiderPose& pose, std::optional<unsigned> level) {
        place(pose);
        deform_skin(pose, level);
    }

    void set_ghost_color(glm::vec4 tint) {
        for (auto& body : bodies) if (body) body->mesh.set_ghost_color(tint);
        board.set_ghost_color(tint);
        opaque_deck.reset();
        pending_draw.reset();
    }

    bool shade(const CourseScene& scene, Geometry& geometry, const RiderLightPose& pose, const glm::mat3& mesh_axes,
               const MeshCoefficients& coefficients, bool placed_light) {
        const auto rotation = pose.basis * mesh_axes;
        float radius = 0;
        if (!scene.active_lamps().empty()) {
            SceneryBounds bounds;
            for (const auto& v : geometry.vertices) bounds.include(v.position);
            radius = glm::length(bounds.high - bounds.center());
        }
        scene.light_model(light, MeshLighting::Path::Rider, coefficients, pose.origin, radius);
        bool changed = false;
        const auto set_color = [&](auto& v, float visibility = 1.f) {
            const auto color = vertex_color(light.sample(pose.origin, rotation * v.normal, visibility));
            changed |= v.color != color;
            v.color = color;
        };
        auto source = std::span(geometry.vertices).first(geometry.faces.normals.size());
        // G 1008db44/1008dbdd disable the volume for one-time lighting.
        // Placed lighting requests it for both board and body, including
        // an opaque review actor whose original AI used the one-time path.
        if (placed_light && scene.volumetric_shadows && scene.shadow_grid) {
            std::array<vec3, MeshShadowVolume::batch_size> positions;
            while (!source.empty()) {
                auto batch = source.first(std::min(source.size(), positions.size()));
                for (std::size_t i = 0; i < batch.size(); ++i)
                    positions[i] = pose.origin + rotation * batch[i].position;
                const auto batch_positions = std::span(positions).first(batch.size());
                const MeshShadowVolume volume(scene.trail_shadows, *scene.shadow_grid, batch_positions);
                for (std::size_t i = 0; i < batch.size(); ++i)
                    set_color(batch[i], volume.visibility(batch_positions[i]));
                source = source.subspan(batch.size());
            }
        } else {
            for (auto& v : source) set_color(v);
        }
        for (std::size_t i = geometry.faces.normals.size(); i < geometry.vertices.size(); ++i)
            geometry.vertices[i].color = geometry.vertices[geometry.faces.source_vertex[i]].color;
        return changed;
    }

    void prepare_course(const CourseScene& scene, const glm::mat4& model, const RiderLightPose& light_pose,
                        bool placed_light) {
        const auto light_geometry = [&](Geometry& geometry, const glm::mat3& mesh_axes,
                                        const MeshCoefficients& coefficients) {
            if (!placed_light) return geometry.restore_baked_colors();
            if (!live_light) geometry.keep_baked_colors();
            return shade(scene, geometry, light_pose, mesh_axes, coefficients, true);
        };
        placement = model;
        course_pose_ready = true;
        pending_draw.reset();
        if (active) {
            auto& body = *bodies[*active];
            light_geometry(body.skin, glm::mat3(axes), {});
            cover(body);
            body.mesh.update(body.skin);
        }
        // G 1008e0c1/1008e123 use the same destination pose for lighting
        // both meshes, even though the deck draws with the foot attachment.
        if (light_geometry(deck, glm::mat3(1), deck_coefficients)) board.update(deck);
    }

    void prepare_recorded(PoseSampler& rig, ReplayPair pair, const CourseScene& scene, const glm::mat4& model,
                          const RiderLightPose& light_pose, bool placed_light) {
        remote_deck_world.reset();
        const auto level = detail.select(scene.projection_pixels, light_pose.origin, scene.lighting.cameraPosition);
        const bool pose_changed = !replay_pose || replay_pose->rig != &rig || replay_pose->pair.current != pair.current ||
                                  replay_pose->pair.next != pair.next || replay_pose->pair.fraction != pair.fraction ||
                                  level != active || !rig.has_sampled_replay(pair);
        if (!pose_changed && model == placement) return;
        if (pose_changed) update(rig.sample_replay(pair, level), level);
        prepare_course(scene, model, light_pose, placed_light);
        replay_pose = PreparedReplay{&rig, pair};
    }

    void set_replay_clearance(const Trajectory& path, ReplayPair pair, const PoseSampler& rig,
                              const CourseScene& scene, bool visible_grounded = true) {
        // Eligibility can change without moving or deforming the deck. The
        // actual lift still uses the current, prepared terrain at draw time.
        clearance_scene = scene.display_ground && !ghost && visible_grounded &&
                          replay_clearance_contact(path, pair, rig, placement) ? &scene : nullptr;
        pending_draw.reset();
    }

    Clearance clearance() const {
        const auto* ground = clearance_scene ? clearance_scene->display_ground : nullptr;
        return ground ? Clearance{ground, ground->prepared_revision(), clearance_scene->lighting.cameraPosition}
                      : Clearance{};
    }

    DrawPose resolve_draw(const Clearance& support, bool opaque) const {
        DrawPose pose;
        pose.body = placement * axes;
        pose.board = remote_deck_world ? *remote_deck_world : pose.body * attachment;
        if (support.ground) {
            const auto source = std::span(deck.vertices).first(deck.faces.normals.size());
            const float lift = support.ground->deck_lift(source, pose.board, support.eye);
            pose.body[3].y -= lift;
            pose.board[3].y -= lift;
        }
        if (opaque && powder_settle > 0.f) {
            pose.body[3].y += powder_settle;
            pose.board[3].y += powder_settle;
        }
        return pose;
    }

    std::optional<render::DeckOccluder> deck_occluder() {
        if (!opaque_deck || !course_pose_ready) return {};
        const auto support = clearance();
        // Hand the exact supported pose to the next draw. A new terrain
        // preparation invalidates it even if the rider didn't need a new pose.
        if (!pending_draw || pending_draw->clearance != support)
            pending_draw = PendingDraw{resolve_draw(support, true), support};
        const auto& model = pending_draw->pose.board;
        const auto center = vec3(model * vec4(opaque_deck->center, 1.f));
        const vec3 x(model[0]), y(model[1]), z(model[2]);
        const float sx = glm::length(x), sy = glm::length(y), sz = glm::length(z);
        if (!(sx > 0.f && sy > 0.f && sz > 0.f)) return {};
        const vec3 across = x / sx, along = z / sz;
        if (!(std::abs(glm::dot(glm::cross(across, along), y / sy)) > 1e-6f)) return {};

        const auto half_extent = opaque_deck->half_extent * glm::vec2(sx, sz);
        const float reach = glm::length(half_extent) + .5f;
        const float reach2 = reach * reach;
        if (!fits_vertex(dvec3(center)) || !(half_extent.x > 0.f && half_extent.y > 0.f) || !std::isfinite(reach2))
            return {};
        return render::DeckOccluder{vec4(center, reach2), vec4(across, half_extent.x), vec4(along, half_extent.y)};
    }

    std::optional<unsigned> draw(LightOcclusion* occlusion, std::optional<float> ghost_opacity = {}) {
        if (ghost) occlusion = nullptr;
        const auto support = ghost_opacity ? Clearance{} : clearance();
        const auto submit = [&](const DrawPose& pose) {
            if (active) bodies[*active]->mesh.draw(pose.body, bodies[*active]->skin, occlusion, ghost_opacity);
            board.draw(pose.board, deck, occlusion, ghost_opacity);
        };
        if (pending_draw && !ghost_opacity && pending_draw->clearance == support)
            submit(pending_draw->pose);
        else
            submit(resolve_draw(support, !ghost_opacity));
        pending_draw.reset();
        if (active) return bodies[*active]->slot;
        return {};
    }
};

RiderModel::RiderModel(const Installation& game, render::IRenderer& renderer, TextureLibrary& textures,
                       std::string_view player_config, std::string_view animation_file, std::string_view board_config)
    : data_(std::make_unique<Data>(game, renderer, textures, player_config, animation_file, board_config, nullptr, 1.f)) {
    if (resource_key(animation_file).ends_with(".dat"))
        data_->preview_replay_count = static_cast<std::size_t>(std::llround(duration() * 100.0));
}

RiderModel::RiderModel(const CourseSource& source, const CourseScene& scene, std::string_view player_config,
                       std::string_view board_config, std::vector<ReplayAnimation> animations, glm::vec4 tint)
    : data_(std::make_unique<Data>(source.game, source.renderer, source.textures, player_config,
                                   std::move(animations), board_config, &scene, tint.a)) {
    if (data_->ghost) data_->set_ghost_color(tint);
}
RiderModel::RiderModel(const CourseSource& source, const CourseScene& scene, const PoseSampler& rig,
                       const BoardConfig& board, bool turn_deck, RiderLightOverride light_override)
    : data_(std::make_unique<Data>(source, scene, rig, board, turn_deck, light_override)) {}

RiderModel::~RiderModel() = default;
double RiderModel::duration() const { return data_->sampler.value().duration(); }
PoseSampler& RiderModel::recorded_sampler() { return data_->sampler.value(); }
glm::vec2 RiderModel::board_half_extent() const { return data_->board_half_extent; }
bool RiderModel::uses_live_lighting() const { return data_->live_light; }

void RiderModel::set_board_snow_coat(const CourseScene& scene, const BoardSnowMap& map) {
    const auto extent = data_->board_half_extent;
    if (scene.wobble_snow && data_->on_course && !data_->ghost && extent.x > 0.f && extent.y > 0.f)
        data_->board.set_snow_coat(map, extent);
    else
        data_->board.clear_snow_coat();
}

void RiderModel::set_snow_coat(const CourseScene& scene, const RiderCoating* coating) {
    data_->set_snow(coating && scene.wobble_snow && data_->on_course && !data_->ghost ? &coating->coat() : nullptr);
}

void RiderModel::set_powder_settle(float depth) {
    data_->powder_settle = data_->on_course && !data_->ghost ? std::max(0.f, depth) : 0.f;
    data_->pending_draw.reset();
}

void RiderModel::replace_ghost(const Installation& game, std::vector<ReplayAnimation> animations, glm::vec4 tint) {
    const std::string player(data_->sampler->player_config());
    data_->sampler.emplace(game, player, std::move(animations));
    data_->replay_pose.reset();
    data_->clearance_scene = nullptr;
    data_->set_ghost_color(tint);
}

std::optional<RecordedPreviewPose> RiderModel::prepare_preview(double seconds) {
    if (!std::isfinite(seconds)) throw std::runtime_error("Pose time must be finite");
    data_->course_pose_ready = false;
    data_->pending_draw.reset();
    data_->replay_pose.reset();
    const double time = std::clamp(seconds, 0.0, duration());
    auto& body = *data_->bodies[0];
    if (data_->preview_replay_count) {
        const auto pair = named_pair(data_->preview_replay_count, time * 100.0);
        if (const auto& previous = data_->preview_recorded_pose;
            previous && previous->pair.current == pair.current && previous->pair.next == pair.next &&
            previous->pair.fraction == pair.fraction) return previous;

        // Use the course pose (including the leg solver), but not the
        // recorded position, course orientation, or an initial deck turn.
        const auto pose = data_->sampler->sample_replay(pair);
        data_->axes = skeleton_to_recording(pose.flip_z);
        data_->attachment = board_matrix(pose);
        if (pose.flip_z) data_->attachment = reversed_attachment(data_->attachment, data_->longitudinal_offset);
        data_->active = 0;
        body.skin.deform(pose.positions, pose.flip_z);
        body.mesh.update(body.skin);
        data_->preview_recorded_pose = RecordedPreviewPose{pair, pose.flip_z};
        return data_->preview_recorded_pose;
    }

    if (time != data_->preview_time) {
        data_->update(data_->sampler->sample(time), 0);
        body.mesh.update(body.skin);
        data_->preview_time = time;
    }
    return {};
}

void RiderModel::prepare(const Trajectory& path, ReplayPair pair, const CourseScene& scene, const glm::mat4& model,
                         bool smooth_rider) {
    // G 100803e4, 1008de5e: the next record selects the skin even when
    // the interpolated location and the camera are exactly on the first.
    const auto light_pose = RiderLightPose::destination(path, pair, smooth_rider);
    auto& rig = *data_->sampler;
    data_->prepare_recorded(rig, pair, scene, model, light_pose, data_->live_light);
    data_->set_replay_clearance(path, pair, rig, scene);
}

void RiderModel::prepare_review(PoseSampler& rig, const ReviewFrame& frame, const CourseScene& scene) {
    const auto light_pose = RiderLightPose::destination(frame.path, frame.pair);
    // Only the visible rider and board use the animation transform.
    // Review Geometry keeps its own placement for the cone and effects.
    const auto world = replay_transform(frame.path, frame.pair, false);
    data_->prepare_recorded(rig, frame.pair, scene, world, light_pose, data_->review_light);
    data_->set_replay_clearance(frame.path, frame.pair, rig, scene, frame.visible && !frame.airborne);
}

void RiderModel::prepare(LiveRide& ride, const CourseScene& scene) {
    const auto& state = ride.frame();
    data_->clearance_scene = scene.display_ground && !data_->ghost && !state.airborne && !state.falling ? &scene : nullptr;
    data_->remote_deck_world.reset();
    // Race Paint passes zero to G 10084c50 → 1008dcd0. The prior
    // capture supplies translation and leg adjustments, but the newest
    // one supplies orientation, animation, lighting and detail selection.
    const RiderLightPose light_pose{state.display_position(), glm::mat3(state.rotation)};
    glm::mat4 world(state.rotation);
    world[3] = glm::vec4(ride.draw_origin(), 1);
    const auto level = data_->detail.select(scene.projection_pixels, light_pose.origin, scene.lighting.cameraPosition);
    data_->replay_pose.reset();
    data_->update(ride.draw_pose(level), level);
    data_->prepare_course(scene, world, light_pose, data_->live_light);
}

bool RiderModel::prepare_remote(PoseSampler& display_rig, const RemoteRider& rider, const CourseScene& scene) {
    data_->clearance_scene = nullptr;
    data_->pending_draw.reset();
    // G 10082f50 gates node updates on the newest timestamp, not on the
    // pair required for prediction. Recovery leaves prepared nodes in place.
    if (rider.has_sample() && rider.visible_for_presentation()) {
        data_->replay_pose.reset();
        const auto& body = rider.body();
        const RiderLightPose light_pose{body.position, rider.geometry_basis()};
        const auto level = data_->detail.select(scene.projection_pixels, body.position, scene.lighting.cameraPosition);
        glm::mat4 world(light_pose.basis);
        world[3] = glm::vec4(body.position, 1);
        // G 10082f76 draws the same current record twice with a zero blend.
        // Corrected skin and deck share that frame, not the held effect markers.
        display_rig.set_live_pose(rider.accepted_animation());
        const auto pose = display_rig.live_pose(level);
        data_->axes = skeleton_to_recording(pose.flip_z);
        data_->deform_skin(pose, level);
        data_->remote_deck_world = board_matrix(display_rig.display_board(body));
        data_->prepare_course(scene, world, light_pose, data_->live_light);
    }
    return data_->remote_deck_world.has_value();
}

glm::vec2 RiderModel::snow_footprint() const {
    const auto p = (data_->placement * data_->axes) * data_->attachment[3];
    return {p.x, p.z};
}

std::optional<hr::render::DeckOccluder> RiderModel::deck_occluder() const { return data_->deck_occluder(); }
std::optional<unsigned> RiderModel::draw(LightOcclusion* occlusion) const { return data_->draw(occlusion); }
std::optional<unsigned> RiderModel::draw_ghost(float opacity_scale) const {
    return data_->draw(nullptr, opacity_scale);
}

glm::vec3 RiderModel::display_origin() const { return glm::vec3(data_->placement[3]); }

} // namespace boarder
