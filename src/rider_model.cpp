#include "rider_model.hpp"
#include "world.hpp"
#include "board_config.hpp"
#include "live_ride.hpp"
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

// One mesh upload and one contiguous draw range per material. On course
// even a rigid board has changing vertex colors.
class ModelMesh {
    render::IRenderer& renderer_;
    render::MeshHandle handle_ = 0;
    struct Group : render::DrawItem {
        ReflectionPass reflection;
    };
    std::vector<Group> draws_;
public:
    explicit ModelMesh(render::IRenderer& renderer) : renderer_(renderer) {}
    ModelMesh(const ModelMesh&) = delete;
    ModelMesh& operator=(const ModelMesh&) = delete;
    ~ModelMesh() {
        if (handle_ && !renderer_.deviceLost()) renderer_.destroyMesh(handle_);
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

    void upload(const Geometry& geometry, bool dynamic, const std::string& name) {
        handle_ = renderer_.createMesh({.vertices = geometry.vertices, .indices = geometry.faces.indices,
                                        .dynamic = dynamic, .debugName = name});
        if (!handle_) throw std::runtime_error("Cannot upload mesh: " + name);
    }

    void update(const Geometry& geometry) {
        if (!handle_) upload(geometry, true, "Rider skin");
        else renderer_.updateMesh(handle_, geometry.vertices, geometry.faces.indices);
    }
    void set_ghost_color(glm::vec4 color) {
        for (auto& draw : draws_) {
            draw.material.color = color;
            draw.material.blend = render::BlendMode::AlphaBlend;
            draw.material.depthWrite = false;
        }
    }
    void draw(const glm::mat4& model, const Geometry& geometry, LightOcclusion* occlusion) {
        SceneryBounds bounds;
        if (occlusion) {
            occlusion->mesh(handle_, geometry.vertices, geometry.faces.indices, true);
            for (const auto& vertex : geometry.vertices)
                bounds.include(glm::vec3(model * glm::vec4(vertex.position, 1)));
        }
        for (auto& draw : draws_) {
            draw.mesh = handle_;
            draw.model = model;
            renderer_.draw(draw);
            if (occlusion) occlusion->submit(draw, bounds.center(), glm::length(bounds.high - bounds.center()));
            if (draw.reflection.texture) draw.reflection.submit(renderer_, draw);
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

        Body(render::IRenderer& renderer, unsigned authored_slot) : mesh(renderer), slot(authored_slot) {}
    };
    std::array<std::optional<Body>, 5> bodies;
    RiderDetail detail;
    std::optional<unsigned> active;
    ModelMesh board;
    Geometry deck;
    MeshLighting light;
    MeshCoefficients deck_coefficients;
    glm::mat4 placement{1}, attachment;
    glm::mat4 axes = skeleton_axes;
    std::optional<glm::mat4> remote_deck_world;
    double preview_time = -1;
    std::optional<ReplayPair> replay_pose;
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
            if (bake_light) {
                // G 1008daf0 lights all registered skins before animating
                // them. The original applies the skin axes at registration.
                const double scale = rig.uniform_scale();
                bind_positions.resize(mesh.positions.size());
                std::ranges::transform(mesh.positions, bind_positions.begin(), [scale](const auto& p) {
                    return dvec3(p[0], p[1], p[2]) * scale;
                });
                body.skin.deform(bind_positions, false);
                shade(*scene, body.skin, {}, glm::mat3(skeleton_to_recording(false)), {}, false);
            }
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
        board.upload(deck, live_light || review_light, mesh.name);
        if (!on_course) deck = {};
    }

    void deform_skin(const RiderPose& pose, std::optional<unsigned> level) {
        active = level;
        if (active) bodies[*active]->skin.deform(pose.positions, on_course && pose.flip_z);
    }

    void update(const RiderPose& pose, std::optional<unsigned> level) {
        place(pose);
        deform_skin(pose, level);
    }

    void set_ghost_color(glm::vec4 tint) {
        for (auto& body : bodies) if (body) body->mesh.set_ghost_color(tint);
        board.set_ghost_color(tint);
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
        if (active) {
            auto& body = *bodies[*active];
            light_geometry(body.skin, glm::mat3(axes), {});
            body.mesh.update(body.skin);
        }
        // G 1008e0c1/1008e123 use the same destination pose for lighting
        // both meshes, even though the deck draws with the foot attachment.
        if (light_geometry(deck, glm::mat3(1), deck_coefficients)) board.update(deck);
    }

    void prepare_recorded(PoseSampler& rig, ReplayPair pair, const CourseScene& scene, const glm::mat4& model,
                          const RiderLightPose& light_pose, bool placed_light) {
        const auto level = detail.select(scene.projection_pixels, light_pose.origin - scene.lighting.cameraPosition);
        const bool pose_changed = !replay_pose || replay_pose->current != pair.current || replay_pose->next != pair.next ||
                                  replay_pose->fraction != pair.fraction || level != active || !rig.has_sampled_replay(pair);
        if (!pose_changed && model == placement) return;
        if (pose_changed) update(rig.sample_replay(pair, level), level);
        prepare_course(scene, model, light_pose, placed_light);
        replay_pose = pair;
    }

    std::optional<unsigned> draw(LightOcclusion* occlusion) {
        if (ghost) occlusion = nullptr;
        const auto world = placement * axes;
        if (active) bodies[*active]->mesh.draw(world, bodies[*active]->skin, occlusion);
        board.draw(remote_deck_world ? *remote_deck_world : world * attachment, deck, occlusion);
        if (active) return bodies[*active]->slot;
        return {};
    }
};

RiderModel::RiderModel(const Installation& game, render::IRenderer& renderer, TextureLibrary& textures,
                       std::string_view player_config, std::string_view animation_file, std::string_view board_config)
    : data_(std::make_unique<Data>(game, renderer, textures, player_config, animation_file, board_config, nullptr, 1.f)) {}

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

void RiderModel::replace_ghost(const Installation& game, std::vector<ReplayAnimation> animations, glm::vec4 tint) {
    const std::string player(data_->sampler->player_config());
    data_->sampler.emplace(game, player, std::move(animations));
    data_->replay_pose.reset();
    data_->set_ghost_color(tint);
}

void RiderModel::prepare_preview(double seconds) {
    if (!std::isfinite(seconds)) throw std::runtime_error("Pose time must be finite");
    const double time = std::clamp(seconds, 0.0, duration());
    if (time == data_->preview_time) return;
    data_->update(data_->sampler->sample(time), 0);
    data_->bodies[0]->mesh.update(data_->bodies[0]->skin);
    data_->preview_time = time;
}

void RiderModel::prepare(const Trajectory& path, ReplayPair pair, const CourseScene& scene, const glm::mat4& model,
                         bool smooth_rider) {
    // G 100803e4, 1008de5e: the next record selects the skin even when
    // the interpolated location and the camera are exactly on the first.
    const auto light_pose = RiderLightPose::destination(path, pair, smooth_rider);
    data_->prepare_recorded(*data_->sampler, pair, scene, model, light_pose, data_->live_light);
}

void RiderModel::prepare_review(PoseSampler& rig, const ReviewFrame& frame, const CourseScene& scene) {
    const auto light_pose = RiderLightPose::destination(frame.path, frame.pair);
    glm::mat4 world(light_pose.basis);
    world[3] = glm::vec4(frame.origin, 1);
    data_->prepare_recorded(rig, frame.pair, scene, world, light_pose, data_->review_light);
}

void RiderModel::prepare(LiveRide& ride, const CourseScene& scene) {
    const auto& state = ride.frame();
    const RiderLightPose light_pose{state.display_position(), glm::mat3(state.rotation)};
    glm::mat4 world(state.rotation);
    world[3] = glm::vec4(light_pose.origin, 1);
    const auto level = data_->detail.select(scene.projection_pixels, light_pose.origin - scene.lighting.cameraPosition);
    data_->replay_pose.reset();
    data_->update(ride.pose(level), level);
    data_->prepare_course(scene, world, light_pose, data_->live_light);
}

bool RiderModel::prepare_remote(PoseSampler& display_rig, const RemoteRider& rider, const CourseScene& scene) {
    // G 10082f50 gates node updates on the newest timestamp, not on the
    // pair required for prediction. Recovery leaves prepared nodes in place.
    if (rider.has_sample() && rider.visible_for_presentation()) {
        const auto& body = rider.body();
        const RiderLightPose light_pose{body.position, rider.geometry_basis()};
        const auto level = data_->detail.select(scene.projection_pixels, body.position - scene.lighting.cameraPosition);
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

std::optional<unsigned> RiderModel::draw(LightOcclusion* occlusion) const { return data_->draw(occlusion); }
} // namespace boarder
