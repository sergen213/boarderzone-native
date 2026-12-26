#include "rider_model.hpp"
#include "board_config.hpp"
#include "live_ride.hpp"
#include "replay_clock.hpp"
#include "rider_detail.hpp"
#include "trajectory.hpp"
#include "rider_faces.hpp"
#include "mesh_materials.hpp"
#include "pose.hpp"
#include "replay_transform.hpp"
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

struct Geometry {
    std::vector<render::Vertex> vertices;
    RiderFaces faces;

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
              TextureLibrary& textures, Geometry& geometry, std::span<const dvec3> positions, bool dynamic,
              bool prelit) {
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
        if (!positions.empty()) {
            geometry.deform(positions, false);
            upload(geometry, dynamic, mesh.name);
        }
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
    double time = -1;
    bool on_course;
    bool ghost = false;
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
         std::string_view player_config, Animation animation, std::string_view board_config, bool course)
        : sampler(std::in_place, game, player_config, std::move(animation)), board(renderer), on_course(course) {
        // Fresh DAT actors have no initial stance field (G 10085b53).
        load(game, renderer, textures, {game, board_config}, *sampler, false);
    }

    Data(const CourseSource& source, const LiveRide& ride, bool turn_deck)
        : board(source.renderer), on_course(true) {
        load(source.game, source.renderer, source.textures, ride.board_config(), ride.sampler(), turn_deck);
    }

    void load(const Installation& game, render::IRenderer& renderer, TextureLibrary& textures,
              const BoardConfig& board_config, const PoseSampler& rig, bool turn_deck) {
        longitudinal_offset = float(rig.board_offset().z);
        const auto& clothing = block(rig.mesh_settings(), "mat_list");
        const auto skins = rig.skins();
        // Preserve registration order even if a later level returns to an
        // earlier file. All stock levels of one rider share a single HX.
        std::array<std::optional<surrender::Database>, 5> models;
        for (unsigned i = 0; i < skins.size(); ++i) {
            const auto& source = skins[i];
            auto& file = models[std::ranges::find(skins, source.mesh_file, &RiderSkin::mesh_file) - skins.begin()];
            if (!file) file.emplace(surrender::load_hx(game.require(source.mesh_file)));
            const auto& mesh = rider_mesh(*file, source.mesh_name);
            if (source.vertices != mesh.positions.size())
                throw std::runtime_error("HX/SKN vertex count mismatch: " + mesh.name);
            auto& body = bodies[i].emplace(renderer, source.slot);
            body.mesh.load(*file, mesh, clothing, textures, body.skin, {}, true, on_course);
            if (on_course) detail.add(mesh, rig.uniform_scale(), source.pixels);
        }
        const BoardAsset asset(game, board_config);
        const auto& mesh = asset.mesh();
        deck_coefficients = mesh_coefficients(asset.triangle, asset.slot.index);
        auto geometry = rig.board_geometry(mesh, asset.triangle, board_config.placement, ModelAxes(game));
        if (turn_deck) geometry.turn_for_goofy();
        board_half_extent = geometry.half_extent;
        board.load(asset.database, mesh, asset.materials, textures, deck, geometry.vertices, on_course, on_course);
        if (!on_course) deck = {};
    }

    void update(const RiderPose& pose, std::optional<unsigned> level) {
        place(pose);
        active = level;
        if (active) bodies[*active]->skin.deform(pose.positions, on_course && pose.flip_z);
    }

    void set_ghost_color(glm::vec4 tint) {
        ghost = tint.a < 1;
        for (auto& body : bodies) if (body) body->mesh.set_ghost_color(tint);
        board.set_ghost_color(tint);
    }

    void illuminate(const CourseScene& scene, const glm::mat4& model, bool placed_light) {
        placement = model;
        // G 1008e490, 1008db85 and 1008e0c1: Low detail and translucent
        // ghosts still get light, but sample it in model space at the origin.
        const bool placed = scene.player_lit && placed_light;
        const auto origin = placed ? vec3(model[3]) : vec3(0);
        const auto shade = [&](Geometry& geometry, const glm::mat4& transform, const MeshCoefficients& coefficients) {
            const glm::mat3 rotation(transform);
            float radius = 0;
            if (!scene.active_lamps().empty()) {
                SceneryBounds bounds;
                for (const auto& v : geometry.vertices) bounds.include(v.position);
                radius = glm::length(bounds.high - bounds.center());
            }
            scene.light_model(light, MeshLighting::Path::Rider, coefficients, origin, radius);
            bool changed = false;
            const auto set_color = [&](auto& v, std::uint32_t color) {
                changed |= v.color != color;
                v.color = color;
            };
            auto source = std::span(geometry.vertices).first(geometry.faces.normals.size());
            // G 1008db44/1008dbdd pass zero for unplaced lighting. Only
            // 1008e0a0/1008e102 request the detail switch (10048fe0).
            if (placed && scene.volumetric_shadows && scene.shadow_grid) {
                std::array<vec3, MeshShadowVolume::batch_size> positions;
                while (!source.empty()) {
                    auto batch = source.first(std::min(source.size(), positions.size()));
                    for (std::size_t i = 0; i < batch.size(); ++i)
                        positions[i] = vec3(transform * vec4(batch[i].position, 1));
                    const MeshShadowVolume volume(scene.trail_shadows, *scene.shadow_grid,
                                                  std::span(positions).first(batch.size()));
                    for (std::size_t i = 0; i < batch.size(); ++i) {
                        auto& v = batch[i];
                        const auto visibility = volume.visibility(positions[i]);
                        set_color(v, vertex_color(light.sample(origin, rotation * v.normal, visibility)));
                    }
                    source = source.subspan(batch.size());
                }
            } else {
                for (auto& v : source)
                    set_color(v, vertex_color(light.sample(origin, placed ? rotation * v.normal : v.normal)));
            }
            for (std::size_t i = geometry.faces.normals.size(); i < geometry.vertices.size(); ++i)
                geometry.vertices[i].color = geometry.vertices[geometry.faces.source_vertex[i]].color;
            return changed;
        };
        const auto world = model * axes;
        if (active) {
            auto& body = *bodies[*active];
            shade(body.skin, world, {});
            body.mesh.update(body.skin);
        }
        if (shade(deck, world * attachment, deck_coefficients)) board.update(deck);
    }

    std::optional<unsigned> draw(LightOcclusion* occlusion) {
        if (ghost) occlusion = nullptr;
        const auto world = placement * axes;
        if (active) bodies[*active]->mesh.draw(world, bodies[*active]->skin, occlusion);
        board.draw(world * attachment, deck, occlusion);
        if (active) return bodies[*active]->slot;
        return {};
    }
};

RiderModel::RiderModel(const Installation& game, render::IRenderer& renderer, TextureLibrary& textures,
                       std::string_view player_config, std::string_view animation_file, std::string_view board_config)
    : data_(std::make_unique<Data>(game, renderer, textures, player_config, animation_file, board_config, false)) {}

RiderModel::RiderModel(const CourseSource& source, std::string_view player_config, std::string_view board_config,
                       std::vector<ReplayAnimation> animations, glm::vec4 tint)
    : data_(std::make_unique<Data>(source.game, source.renderer, source.textures, player_config,
                                   std::move(animations), board_config, true)) {
    if (tint.a < 1) data_->set_ghost_color(tint);
}
RiderModel::RiderModel(const CourseSource& source, const LiveRide& ride, bool turn_deck)
    : data_(std::make_unique<Data>(source, ride, turn_deck)) {}

RiderModel::~RiderModel() = default;
double RiderModel::duration() const { return data_->sampler.value().duration(); }
PoseSampler& RiderModel::recorded_sampler() { return data_->sampler.value(); }
glm::vec2 RiderModel::board_half_extent() const { return data_->board_half_extent; }

void RiderModel::replace_ghost(const Installation& game, std::vector<ReplayAnimation> animations, glm::vec4 tint) {
    const std::string player(data_->sampler->player_config());
    data_->sampler.emplace(game, player, std::move(animations));
    data_->time = -1; // Force the first pose upload even when the old ghost was at tick zero.
    data_->set_ghost_color(tint);
}

void RiderModel::prepare_preview(double seconds) {
    if (!std::isfinite(seconds)) throw std::runtime_error("Pose time must be finite");
    const double time = std::clamp(seconds, 0.0, duration());
    if (time == data_->time) return;
    data_->update(data_->sampler->sample(time), 0);
    data_->bodies[0]->mesh.update(data_->bodies[0]->skin);
    data_->time = time;
}

void RiderModel::prepare(const Trajectory& path, double sample, const CourseScene& scene, const glm::mat4& model) {
    // G 100803e4, 1008de5e: the next record selects the skin even when
    // the interpolated location and the camera are exactly on the first.
    const auto next = std::min(std::size_t(replay_display_tick(sample)) + 1, path.points.size() - 1);
    const auto& p = path.points[next];
    const auto level = data_->detail.select(scene.projection_pixels, vec3(p.x, p.y, p.z) - scene.lighting.cameraPosition);
    const double time = std::min(sample / 100., duration());
    if (time == data_->time && model == data_->placement && level == data_->active) return;
    if (time != data_->time || level != data_->active) data_->update(data_->sampler->sample(time, level), level);
    data_->illuminate(scene, model, !data_->ghost);
    data_->time = time;
}

void RiderModel::prepare(LiveRide& ride, const CourseScene& scene, bool placed_light) {
    const auto& state = ride.frame();
    glm::mat4 world(state.rotation);
    world[3] = glm::vec4(state.display_position(), 1);
    const auto level = data_->detail.select(scene.projection_pixels, vec3(world[3]) - scene.lighting.cameraPosition);
    data_->update(ride.pose(level), level);
    data_->illuminate(scene, world, placed_light);
}

std::optional<unsigned> RiderModel::draw(LightOcclusion* occlusion) const { return data_->draw(occlusion); }
} // namespace boarder
