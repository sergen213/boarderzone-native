#include "ride_objects.hpp"
#include "fence_layout.hpp"
#include "career.hpp"
#include "model_axes.hpp"
#include "placement_mask.hpp"
#include "ride_forces.hpp"
#include "ride_legs.hpp"
#include "surrender/hx.hpp"
#include "world_config.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace boarder {
// G 10003430 pads the referenced vertices, not the visual model.
RideFaceBlock::RideFaceBlock(std::span<const RideTriangle> faces) : triangles(faces) {
    for (const auto& face : triangles)
        for (const auto point : face) bounds.include(point);
    bounds.low -= .001f;
    bounds.high += .001f;
}

namespace {
using glm::vec3;
using glm::dvec3;

double dot_zyx(dvec3 a, dvec3 b) {
    return a.z * b.z + a.y * b.y + a.x * b.x;
}

// HTL 100058f0. The second and third rows sum X and Z first. The same
// operation on the transpose takes world-space points into object space.
vec3 rotate(const RideBasis& m, dvec3 p, bool transpose = false) {
    const int row = transpose ? 1 : 3, col = transpose ? 3 : 1;
    return {float(m[col * 2] * p.z + m[col] * p.y + m[0] * p.x),
            float(m[row + col * 2] * p.z + m[row] * p.x + m[4] * p.y),
            float(m[8] * p.z + m[row * 2] * p.x + m[row * 2 + col] * p.y)};
}

// HTL 100021d0 adds the translation before rounding the row result.
vec3 transform_point(const RideBasis& m, dvec3 p, vec3 origin) {
    for (int k = 0; k < 3; ++k) {
        const auto* row = &m[3 * k];
        origin[k] = float(row[0] * p.x + row[1] * p.y + row[2] * p.z + origin[k]);
    }
    return origin;
}

struct Segment {
    vec3 start, end;
    float squared = std::numeric_limits<float>::max();
    vec3 normal{};
    bool odd = false;
};

// HTL 10002240 takes the differences in registers, storing only the cross.
vec3 cross_at(vec3 origin, vec3 a, vec3 b) {
    return vec3(glm::cross(dvec3(a) - dvec3(origin), dvec3(b) - dvec3(origin)));
}

// G 100022da and 1011af66 compare both crosses to the first, not
// to the face normal. On the extension of edge AB that cross vanishes.
bool within_face(const RideTriangle& face, vec3 point) {
    const vec3 edge = cross_at(face[0], face[1], point);
    return dot_zyx(edge, cross_at(face[1], face[2], point)) >= 0 &&
           dot_zyx(edge, cross_at(face[2], face[0], point)) >= 0;
}

// G 1011ae00 (non-3DNow path). Both endpoints and all three edges are
// inclusive. Adjacent triangles can both count, changing intersection parity.
bool triangle_hit(const Segment& ray, const RideTriangle& face, vec3 normal, float plane, vec3& point) {
    const dvec3 delta = dvec3(ray.end) - dvec3(ray.start);
    const double along = dot_zyx(delta, normal);
    if (along == 0) return false;
    const float denominator = float(along);
    const float offset = float(plane - dot_zyx(ray.start, normal));
    if (denominator > 0 ? (offset < 0 || offset > denominator) : (offset > 0 || offset < denominator)) return false;
    const float t = offset / denominator;
    point = ray.start + vec3(delta * double(t));
    return within_face(face, point);
}

constexpr std::size_t faces_per_block = 20;

// G 10002a80 / 10002d50: a ray must strictly overlap its block's box.
// That also implies overlap with the batch box (G 10002a60), so another
// aggregate gate cannot reject a ray accepted here.
template<std::size_t N, class Hit>
void visit_hits(const RideObject& object, const std::array<Segment, N>& rays, Hit hit) {
    std::array<SceneryBounds, N> ray_bounds;
    for (std::size_t i = 0; i < N; ++i) {
        const auto& ray = rays[i];
        ray_bounds[i] = {glm::min(ray.start, ray.end), glm::max(ray.start, ray.end)};
    }
    const auto visit = [&](const RideFaceBlock& block) {
        const auto& box = block.bounds;
        std::array<std::size_t, N> active;
        std::size_t count = 0;
        for (std::size_t i = 0; i < N; ++i) {
            const auto& [low, high] = ray_bounds[i];
            if (low.x < box.high.x && high.x > box.low.x && low.y < box.high.y && high.y > box.low.y &&
                low.z < box.high.z && high.z > box.low.z)
                active[count++] = i;
        }
        if (!count) return;
        for (const auto& face : block.triangles) {
            const auto normal = cross_at(face[0], face[1], face[2]);
            const float plane = float(dot_zyx(face[0], normal));
            for (std::size_t j = 0; j < count; ++j) {
                const auto i = active[j];
                vec3 point;
                if (triangle_hit(rays[i], face, normal, plane, point)) hit(i, normal, point);
            }
        }
    };
    if (object.blocks.empty()) visit(RideFaceBlock(object.triangles));
    else for (const auto& block : object.blocks) visit(block);
}

void intersect(Segment& ray, vec3 normal, vec3 point) {

    // G 10002f4d. Count every crossing, including ties, but keep the first
    // normal at the nearest strictly smaller (unrounded) squared distance.
    ray.odd = !ray.odd;
    const dvec3 separation = dvec3(point) - dvec3(ray.start);
    const double squared = dot_zyx(separation, separation);
    if (squared < ray.squared) {
        ray.squared = float(squared);
        ray.normal = normal;
    }
}

struct Probe {
    vec3 local, direction;
};

// G 1009cca3–1009cd69. Cast back through the body origin, not along
// the terrain normal. With zero displacement there is no crossing.
std::array<Probe, 3> make_probes(const BoardProbeHeights& heights) {
    constexpr std::array longitudinal{0.f, .42f, -.42f};
    std::array<Probe, 3> probes;
    for (unsigned i = 0; i < probes.size(); ++i) {
        const vec3 local{0, heights[i], longitudinal[i]};
        const float squared = float(dot_zyx(local, local));
        probes[i] = {local, squared == 0 ? vec3(0) : vec3(-dvec3(local) * ride_inverse_root(squared))};
    }
    return probes;
}

void query_object(const RideBody& body, const std::array<Probe, 3>& probes, const RideObject& object,
                  std::array<SceneryContact, 4>& contacts, std::optional<float>* selected_radius) {
    // G 1009ce03, 10003570, 100039d0. Translation precedes rotation into
    // the object's frame; each operation ends with a float store.
    const float length = float(2.0 * object.radius + 3.1f);
    const float inverse_scale = 1.f / object.scale;
    const vec3 relative = body.position - object.origin;
    std::array<Segment, 3> rays;
    for (unsigned i = 0; i < rays.size(); ++i) {
        const vec3 direction = rotate(body.rotation, probes[i].direction * length);
        const vec3 position = transform_point(body.rotation, probes[i].local, relative);
        auto& ray = rays[i];
        ray.start = rotate(object.rotation, position, true) * inverse_scale;
        ray.end = ray.start + rotate(object.rotation, direction, true) * inverse_scale;
    }
    visit_hits(object, rays, [&](std::size_t i, vec3 normal, vec3 point) { intersect(rays[i], normal, point); });
    // G 1009d2a4..1009d31b selects a whole object before comparing individual depths.
    if (selected_radius && (rays[0].odd || rays[1].odd || rays[2].odd) &&
        (!*selected_radius || object.radius > **selected_radius))
        *selected_radius = object.radius;
    // G 10003c2e checks slot zero even when processing a tip.
    // The depth remains in mesh units. G 1009d359 takes the minimum over
    // objects, before terrain selection or normal normalization.
    const bool convert = rays[0].squared > 0;
    for (unsigned i = 0; i < rays.size(); ++i) {
        auto& ray = rays[i];
        if (!ray.odd) continue;
        float depth = ray.squared;
        if (convert) depth = float(depth * ride_inverse_root(depth));
        if (depth < contacts[i].depth) contacts[i] = {depth, rotate(object.rotation, ray.normal)};
    }
}

vec3 object_point(const RideBody& body, vec3 point, const RideObject& object) {
    const auto relative = transform_point(body.rotation, point, body.position - object.origin);
    return rotate(object.rotation, relative, true) * (1.f / object.scale);
}

// G 10002210 projects through a stored plane constant and a stored
// multiplier. The three edge tests see the rounded projected point.
float squared_distance(vec3 center, const RideTriangle& face, vec3 normal) {
    const dvec3 n = normal;
    const double area = n.x * n.x + n.y * n.y + n.z * n.z;
    float closest = std::numeric_limits<float>::max();
    if (area > 0) {
        const double offset = float(dot_zyx(face[0], n)) -
                              (center.x * n.x + center.y * n.y + center.z * n.z);
        const float factor = float(offset / area);
        if (within_face(face, vec3(dvec3(center) + n * double(factor))))
            closest = float(offset * offset / area);
    }

    // G 100030d7 checks all three edges even after a valid projection,
    // then all three vertices. G 100023a0 admits both edge endpoints.
    for (int i = 0; i < 3; ++i) {
        const auto a = face[i], b = face[(i + 1) % 3];
        const dvec3 from_a = dvec3(a) - dvec3(center), from_b = dvec3(b) - dvec3(center);
        closest = std::min(closest, float(dot_zyx(from_a, from_a)));
        const dvec3 edge = b - a;
        const double start = edge.x * float(from_a.x) + edge.z * from_a.z + edge.y * from_a.y;
        if (start * dot_zyx(edge, from_b) > 0) continue;
        const double length = dot_zyx(edge, edge);
        if (length == 0) continue;
        const vec3 cross(glm::cross(dvec3(vec3(from_a)), edge));
        closest = std::min(closest, float(dot_zyx(cross, cross) / length));
    }
    return closest;
}

vec3 closest_normal(const RideObject& object, vec3 center, const HeightField& terrain) {
    float nearest = std::numeric_limits<float>::max();
    vec3 sum(0);
    const auto consider = [&](const RideTriangle& face) {
        const auto normal = cross_at(face[0], face[1], face[2]);
        const float distance = squared_distance(center, face, normal);
        const double difference = double(distance) - nearest;
        const bool tied = difference * difference < .0001f;
        if (!tied && distance >= nearest) return;
        // G 10003212 / 10003312 use HTL 10005b90 for the snow test:
        // add Z, Y and X before the origin, without mesh scale.
        if (std::ranges::none_of(face, [&](vec3 point) {
            vec3 world;
            for (int axis = 0; axis < 3; ++axis) {
                const auto* row = &object.rotation[3 * axis];
                world[axis] = float(dot_zyx(dvec3(row[0], row[1], row[2]), point) + object.origin[axis]);
            }
            return ride_surface_height(terrain, world.x, world.z) > world.y;
        })) return;
        if (!tied) {
            nearest = distance;
            sum = normal;
        } else sum += normal;
    };
    // G 10004130 searches every collision block, even those missed by
    // the clearance rays, but never faces outside the block list.
    if (object.blocks.empty()) std::ranges::for_each(object.triangles, consider);
    else for (const auto& block : object.blocks) std::ranges::for_each(block.triangles, consider);
    const auto direction = rotate(object.rotation, sum);
    const auto length = float(dot_zyx(direction, direction));
    return length > 0 ? vec3(dvec3(direction) * ride_inverse_root(length)) : vec3(0);
}

bool overlaps_hull(const RideBody& body, const RideHull& shape, const RideObject& object, vec3& center) {
    // G 1009c7c0: a slightly oblique ray avoids parallel vertical walls.
    const double reach = 2. * object.radius + 3.1f;
    const auto local = rotate(body.rotation, vec3(float(.01f * reach), float(reach), float(.02f * reach)), true);
    const auto step = rotate(object.rotation, rotate(body.rotation, local), true) * (1.f / object.scale);
    std::array<Segment, 8> rays;
    center = vec3(0);
    for (std::size_t i = 0; i < shape.size(); ++i) {
        rays[i].start = object_point(body, shape[i], object);
        rays[i].end = rays[i].start + step;
        center += rays[i].start;
    }
    center *= .125f;
    visit_hits(object, rays, [&](std::size_t i, vec3, vec3) { rays[i].odd = !rays[i].odd; });
    return std::ranges::any_of(rays, &Segment::odd);
}

bool intersects(const SceneryBounds& box, const SceneryBounds& cell) {
    for (int i = 0; i < 3; ++i)
        if (box.high[i] <= cell.low[i] || box.low[i] >= cell.high[i]) return false;
    return true;
}

bool covers(const SceneryBounds& box, const SceneryBounds& cell) {
    for (int i = 0; i < 3; ++i)
        if (box.low[i] > cell.low[i] || box.high[i] < cell.high[i]) return false;
    return true;
}

constexpr float obstacle_cache_margin = 1.7f;

SceneryBounds obstacle_query_box(vec3 center, double extent) {
    return {vec3(dvec3(center) - extent), vec3(dvec3(center) + extent)};
}

// G 100081e0: reconstruct only the occupied cells near the query instead of
// maintaining a mutable octree shared by the riders.
void visit_query_cells(std::span<const RideObject> objects, const SceneryBounds& query, auto matches, auto visit) {
    const SceneryBounds root{vec3(-4096), {4096, 6000, 4096}};
    const bool in_scene = intersects(query, root);
    // The stock root and 8000 volume threshold yield nine splits. An
    // overlapping leaf can contribute a member outside the actual query.
    constexpr int leaf_depth = 9;
    const auto leaf_size = (root.high - root.low) / float(1 << leaf_depth);
    const SceneryBounds possible_members{query.low - leaf_size, query.high + leaf_size};
    std::array<const RideObject*, 16> local;
    std::vector<const RideObject*> spill;
    std::size_t count = 0;
    for (const auto& object : objects) {
        if (!matches(object)) continue;
        if (object.spatial_bounds && (!in_scene || !intersects(*object.spatial_bounds, possible_members))) continue;
        if (count < local.size()) local[count] = &object;
        else {
            if (count == local.size()) spill.assign(local.begin(), local.end());
            spill.push_back(&object);
        }
        ++count;
    }
    if (!count) return;
    std::span<const RideObject*> pending(spill.empty() ? local.data() : spill.data(), count);

    // G 100065f0 / 10007730: a member stops at the first cell it
    // surrounds on each path. Clearing the pointer on first emission
    // replaces the query stamp, not a comparison of mesh or owner IDs.
    const auto merge = [&](const SceneryBounds& cell, int depth) {
        bool descendants = false;
        for (auto& object : pending) {
            if (!object) continue;
            if (object->spatial_bounds) {
                const auto& box = *object->spatial_bounds;
                if (!intersects(box, cell)) continue;
                if (depth != leaf_depth && !covers(box, cell)) {
                    descendants = true;
                    continue;
                }
            }
            if (!visit(*object)) {
                pending = {};
                return false;
            }
            object = nullptr;
        }
        return descendants;
    };

    // G 100081e0: partial nodes emit immediate members in ascending
    // octant order, draining covered subtrees in place. Only the other
    // descendants wait on the LIFO. A covered subtree is preorder 7..0.
    const auto descend = [&](auto& self, const SceneryBounds& cell, int depth, bool covered) -> void {
        std::array<SceneryBounds, 8> deferred;
        unsigned count_deferred = 0;
        const auto middle = cell.center();
        for (unsigned i = 0; i < 8 && !pending.empty(); ++i) {
            const auto octant = covered ? 7 - i : i;
            auto child = cell;
            // HTL 10008eb0: a set X/Y/Z bit replaces the upper endpoint.
            for (int axis = 0; axis < 3; ++axis)
                (octant & (1u << axis) ? child.high : child.low)[axis] = middle[axis];
            if (!covered && !intersects(query, child)) continue;
            if (!merge(child, depth)) continue;
            if (covered || covers(query, child)) self(self, child, depth + 1, true);
            else deferred[count_deferred++] = child;
        }
        while (count_deferred && !pending.empty()) self(self, deferred[--count_deferred], depth + 1, false);
    };
    if (merge(root, 0)) descend(descend, root, 1, covers(query, root));
}

void visit_candidates(std::span<const RideObject> objects, vec3 center, float radius, RideObstacleCache* cache,
                      auto matches, auto visit) {
    if (objects.empty()) return;
    if (cache) {
        // G 1009bef0 filters the cached order anew at every pose and radius.
        for (const auto* object : cache->nearby(objects, center, radius))
            if (matches(*object) && !visit(*object)) return;
    } else {
        visit_query_cells(objects, obstacle_query_box(center, double(radius) + obstacle_cache_margin), matches, visit);
    }
}

void visit_board_candidates(std::span<const RideObject> objects, vec3 center, RideObstacleCache* cache, auto visit) {
    visit_candidates(objects, center, 1.3f, cache, [&](const RideObject& object) {
        return overlaps_board_query(center, object.center, object.radius);
    }, visit);
}

bool overlaps_objects(const RideBody& body, const RideHull& shape, std::span<const RideObject> objects,
                      const HeightField& terrain, vec3* sum, RideObstacleCache* cache) {
    bool found = false;
    visit_board_candidates(objects, body.position, cache, [&](const RideObject& object) {
        vec3 center;
        if (!overlaps_hull(body, shape, object, center)) return true;
        found = true;
        if (!sum) return false;
        *sum += closest_normal(object, center, terrain);
        return true;
    });
    return found;
}

std::string folded(std::string name) {
    for (char& c : name) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return name;
}

struct Geometry {
    vec3 low, high;
    std::span<const RideTriangle> triangles;
    std::span<const RideFaceBlock> blocks;
};

struct Part {
    vec3 offset;
    bool enable_melt, bake;
    std::vector<vec3> positions, visual_positions;
    std::vector<surrender::Triangle> faces;
    Geometry shared{};
    std::optional<SceneryBounds> tree_crown;
};

struct ObjectPrototype {
    std::vector<Part> parts;
    std::string_view collision_sound_file;
    unsigned texture_draws = 0;
};

surrender::Mesh& model_mesh(surrender::Database& database, const std::string& name, bool allow_empty = false) {
    const auto it = std::ranges::find_if(database.meshes, [&](const auto& mesh) { return folded(mesh.name) == name; });
    if (it == database.meshes.end() || (!allow_empty && it->triangles.empty()))
        throw std::runtime_error("Missing HX model: " + name);
    return *it;
}

struct FenceModel {
    FencePanel dimensions;
    std::size_t face_count;
    std::vector<vec3> visual, collision;
    std::vector<surrender::Triangle> faces;

    FenceModel(const Installation& game, const ModelAxes& axes, const Settings& spec) {
        const auto config = read_settings(game.require(text(spec, "trimesh_file")));
        const auto scale = vector3(config, "scale");
        auto db = surrender::load_hx(game.require(text(config, "hx_file")));
        const auto load = [&](std::string name, std::vector<vec3>& points) -> surrender::Mesh& {
            auto& mesh = model_mesh(db, folded(std::move(name)));
            points.reserve(mesh.positions.size());
            for (const auto p : mesh.positions) points.push_back(axes.position(mesh, p, scale));
            return mesh;
        };
        // 3DE 100118c0 / 10011880 fills slot zero from the first defined model.
        TrimeshSlots slots(config);
        face_count = load(std::move(slots.models[slots.first_visual()]), visual).triangles.size();
        dimensions = fence_panel(spec, visual);
        if (!slots.space.empty()) faces = std::move(load(std::move(slots.space), collision).triangles);
    }
};

// The US and EU installations share these snow-bearing HX pairs. Match
// the actual collision mesh: firs reuse the generic crash sound, and stumps,
// fallen Tree_Old, vehicles and fences have no snow-bearing crown.
std::optional<SceneryBounds> tree_crown(const surrender::Database& db, const ModelAxes& axes,
                                      const std::string& hx, const std::string& space, vec3 scale,
                                      std::string_view placement_class) {
    constexpr std::string_view space_suffix = "_space_object";
    if (!space.ends_with(space_suffix)) return {};
    const auto stem = std::string_view(space).substr(0, space.size() - space_suffix.size());
    if (placement_class != (stem == "tree_alpine03" ? "tree" : stem)) return {};
    constexpr std::array<std::string_view, 2> alpine{"tree_alpine02", "tree_alpine03"};
    constexpr std::array<std::string_view, 4> forest{"tree_fir_1", "tree_fir_2", "tree_fir_cross", "tree_fir_cross_2"};
    std::string_view region;
    if (std::ranges::find(alpine, stem) != alpine.end()) region = "alpine";
    else if (std::ranges::find(forest, stem) != forest.end()) region = "forest";
    else return {};
    const auto model = std::string(stem);
    if (resource_key(hx) != "data/levels/" + std::string(region) + "/objects/" + model + "/" + model + ".hx")
        return {};

    // The two solid firs use the parent LOD for their canopy, with the
    // space model in a second Trimesh in the same database.
    const auto lod = model + "_lod0";
    const auto mesh = std::ranges::find_if(db.meshes, [&](const auto& candidate) {
        return folded(candidate.name) == lod;
    });
    if (mesh == db.meshes.end() || mesh->triangles.empty()) return {};
    SceneryBounds bounds;
    for (const auto p : mesh->positions) bounds.include(axes.position(*mesh, p, scale));
    return bounds;
}

SceneryBounds place_crown(const SceneryBounds& local, const ModelPlacement& transform) {
    SceneryBounds bounds;
    for (float x : {local.low.x, local.high.x})
        for (float y : {local.low.y, local.high.y})
            for (float z : {local.low.z, local.high.z})
                bounds.include(transform.world({x, y, z}));
    return bounds;
}

// Only the space model contributes triangles. The render LODs also
// contribute to the origin used by every ray through the object.
void load_parts(std::vector<Part>& parts, const Installation& game, const ModelAxes& axes,
                const Settings& spec, ModelSource source, std::string_view placement_class) {
    for (const bool second : {false, true}) {
        const auto file = second ? "trimesh_file_2" : "trimesh_file";
        if (!find_setting(spec, file)) continue;
        const auto config = read_settings(game.require(text(spec, file)));
        TrimeshSlots slots(config);
        if (slots.space.empty()) continue;
        const auto name = folded(std::move(slots.space));
        const auto hx = text(config, "hx_file");
        auto db = surrender::load_hx(game.require(hx));
        const auto policy = model_policy(spec, source, second);
        auto& mesh = model_mesh(db, name, policy.bake);
        // G 10133e00 / 10133d60 tests the space index count, not the
        // vertex count. A named, vertex-only model has no collision body.
        if (mesh.triangles.empty()) continue;
        const auto scale = vector3(config, "scale");
        auto& part = parts.emplace_back();
        part.offset = policy.offset;
        part.enable_melt = policy.fit;
        part.bake = policy.bake;
        part.tree_crown = tree_crown(db, axes, hx, name, scale, placement_class);
        part.faces = std::move(mesh.triangles);
        part.positions.reserve(mesh.positions.size());
        for (const auto& p : mesh.positions) part.positions.push_back(axes.position(mesh, p, scale));
        if (!part.bake) continue;
        for (auto& level : slots.models) {
            if (level.empty()) continue;
            const auto lod = folded(std::move(level));
            if (lod == name) continue;
            const auto& visual = model_mesh(db, lod);
            for (const auto& p : visual.positions)
                part.visual_positions.push_back(axes.position(visual, p, scale));
        }
    }
}

float half_diagonal(vec3 extent) {
    const dvec3 half = extent * .5f;
    return std::sqrt(float(dot_zyx(half, half)));
}

// G 10133ebd / 10003db0: polygon models append blocks of twenty to a
// temporary list, then insert each at the head of the collision list.
void store_polygon_faces(std::vector<RideTriangle>& ordered, std::size_t count, auto face_at) {
    ordered.reserve(count);
    while (count) {
        const auto begin = (count - 1) / faces_per_block * faces_per_block;
        for (auto i = begin; i < count; ++i) ordered.push_back(face_at(i));
        count = begin;
    }
}

struct FenceGroup {
    FenceGroupBounds geometry;
    std::vector<RideTriangle> faces;

    void append(const FenceModel& model, const FenceLayout& layout, std::vector<vec3>& points) {
        SceneryBounds visual, space;
        for (const auto local : model.visual) visual.include(layout.transform(local));
        points.clear();
        points.reserve(model.collision.size());
        for (const auto local : model.collision) {
            const auto p = layout.transform(local);
            space.include(p);
            points.push_back(p);
        }
        const auto center = geometry.append(visual, space, model.face_count);
        for (auto& p : points) p = (p - center) + center;
        for (const auto& face : model.faces)
            faces.push_back({points[face[0]], points[face[1]], points[face[2]]});
    }

    RideObject finish(std::vector<RideTriangle>& ordered) const {
        constexpr RideBasis identity{1,0,0, 0,1,0, 0,0,1};
        const auto& bounds = geometry.bounds;
        const auto origin = bounds.center();
        store_polygon_faces(ordered, faces.size(), [&](std::size_t i) {
            const auto& p = faces[i];
            return RideTriangle{p[0] - origin, p[1] - origin, p[2] - origin};
        });
        return {origin, half_diagonal(bounds.high - bounds.low), origin, identity, 1, ordered, {}, 0, {}, bounds};
    }
};

// G 10133990: fit each mesh, store in world space, then subtract the
// combined box midpoint from the collision vertices only. Transforming
// rays by the inverse placement instead loses the world-coordinate stores.
RideObject bake_object(std::vector<RideTriangle>& faces, std::vector<vec3>& points,
                       const Part& part, const ModelPlacement& placement) {
    constexpr RideBasis identity{1,0,0, 0,1,0, 0,0,1};
    vec3 low(std::numeric_limits<float>::max()), high(std::numeric_limits<float>::lowest());
    const auto include = [&](vec3 local) {
        const auto p = placement.world(local);
        low = glm::min(low, p);
        high = glm::max(high, p);
        return p;
    };
    for (const auto p : part.visual_positions) include(p);
    points.clear();
    points.reserve(part.positions.size());
    for (const auto p : part.positions) points.push_back(include(p));
    const vec3 center = (low + high) * .5f;
    for (auto& p : points) p -= center;
    store_polygon_faces(faces, part.faces.size(), [&](std::size_t i) {
        const auto& face = part.faces[i];
        return RideTriangle{points[face[0]], points[face[1]], points[face[2]]};
    });
    return {center, half_diagonal(high - low), center, identity, 1, faces, {}, 0, {}, SceneryBounds{low, high}};
}

Geometry geometry(auto& mesh, const Part& part, std::span<const vec3> positions) {
    auto& triangles = mesh.faces;
    vec3 low = positions.front(), high = low;
    for (const auto p : positions) {
        low = glm::min(low, p);
        high = glm::max(high, p);
    }
    triangles.reserve(part.faces.size());
    for (const auto& face : part.faces)
        triangles.push_back({positions[face[0]], positions[face[1]], positions[face[2]]});
    // G 10003f10: live HX space meshes use a single collision block.
    mesh.blocks.emplace_back(triangles);
    return {low, high, triangles, mesh.blocks};
}
} // namespace

void RideObstacleCache::reset() {
    source_ = {};
    bounds_.reset();
    ordered_.clear();
}

std::span<const RideObject* const> RideObstacleCache::nearby(std::span<const RideObject> objects, vec3 center,
                                                            float radius) {
    // G 10007f40: reuse only if the old padded box contains the new tight
    // box. Do not reorder the result even if the octant query would change.
    const auto tight = obstacle_query_box(center, radius);
    if (bounds_ && source_.data() == objects.data() && source_.size() == objects.size() &&
        intersects(*bounds_, tight) && covers(*bounds_, tight))
        return ordered_;

    // G 10008120 keeps radius + 1.7f live until each corner is stored.
    const auto expanded = obstacle_query_box(center, double(radius) + obstacle_cache_margin);
    reset();
    visit_query_cells(objects, expanded, [](const RideObject&) { return true; }, [&](const RideObject& object) {
        ordered_.push_back(&object);
        return true;
    });
    source_ = objects;
    bounds_ = expanded;
    return ordered_;
}

bool inside_ride_object(const RideBody& body, const RideHull& shape, std::span<const RideObject> objects,
                        const HeightField& terrain, RideObstacleCache* cache) {
    return overlaps_objects(body, shape, objects, terrain, nullptr, cache);
}

std::array<SceneryContact, 4> ride_object_contacts(const RideBody& body, const BoardProbeHeights& heights,
                                                  std::span<const RideObject> objects, RideObstacleCache* cache,
                                                  std::optional<float>* selected_radius) {
    if (selected_radius) selected_radius->reset();
    std::array<SceneryContact, 4> result{};
    std::optional<std::array<Probe, 3>> probes;
    visit_board_candidates(objects, body.position, cache, [&](const RideObject& object) {
        if (!probes) probes = make_probes(heights);
        query_object(body, *probes, object, result, selected_radius);
        return true;
    });
    return result;
}

ModelPlacement::ModelPlacement(const HeightField& terrain, glm::mat3 orientation, vec3 location,
                               vec3 offset, float scale, float melt_height)
    : terrain_(terrain), height_(melt_height) {
    for (int i = 0; i < 9; ++i) {
        rotation[i] = orientation[i % 3][i / 3];
        forward_[i] = rotation[i] * scale;
    }
    if (height_ != 0) {
        // G 10132669..101326fe scales by a stored reciprocal, then transposes.
        const float reciprocal = 1.f / scale;
        for (int i = 0; i < 9; ++i) inverse_[i] = orientation[i / 3][i % 3] * reciprocal;
    }
    origin = transform_point(rotation, offset, location);
}

// G 10132480 clamps the lower strip to its top edge, blends towards
// ground in world space, then restores below-base offsets.
vec3 ModelPlacement::fitted(vec3 vertex) const {
    // G 10133ac5 / 1000d0ab skip only zero. For a negative height,
    // every clamped vertex has a ratio above one and hence zero weight.
    if (height_ == 0) return vertex;
    float weight = 0, offset = 0;
    if (vertex.y > -height_) {
        if (height_ > 0) {
            weight = float(1 - std::max(0., double(vertex.y) / -height_));
            offset = std::max(0.f, vertex.y);
        }
        vertex.y = -height_;
    }
    vec3 point = transform_point(forward_, vertex, origin);
    if (weight > 0) {
        const double ground = ride_surface_height(terrain_, point.x, point.z);
        point.y = float(std::min(ground, (ground - point.y) * weight + point.y)) + offset;
    }
    // G 1013279b stores the subtraction before the same batch transform
    // as the forward pass (10132861; srVP_x86 100062a0 sums X, Y, then Z).
    return transform_point(inverse_, point - origin, vec3(0));
}

vec3 ModelPlacement::world(vec3 vertex) const {
    return transform_point(forward_, fitted(vertex), origin);
}

BoardFrame board_frame(const RideBody& body, const RideLegPose& feet, vec3 offset, bool reversed) {
    // G 1008e240: each point is already in world space before subtraction.
    // Composing a body-local matrix first skips three binary32 stores.
    const auto world = [&](vec3 p) { return transform_point(body.rotation, p, body.position); };
    const auto left = world(feet.left_helper), right = world(feet.right_helper), tip = world(feet.triangle);
    const auto unit = [](vec3 v, float squared_length) {
        if (!(squared_length > 0)) throw std::runtime_error("Degenerate board helper triangle");
        return vec3(dvec3(v) * ride_inverse_root(squared_length));
    };
    // G 1008e2dc spills x² but keeps the y difference live. The
    // perpendicular's length at 1008e3ac has no intermediate spill.
    const vec3 span = left - right;
    const double dy = double(left.y) - right.y;
    const float xx = span.x * span.x;
    auto z = unit(span, float(double(span.z) * span.z + dy * dy + xx));
    if (reversed) z = -z;
    const vec3 perpendicular(glm::cross(dvec3(right - tip), dvec3(z)));
    const auto y = unit(perpendicular, float(dot_zyx(perpendicular, perpendicular)));
    const vec3 x(glm::cross(dvec3(y), dvec3(z)));
    RideBasis axes{x.x,y.x,z.x, x.y,y.y,z.y, x.z,y.z,z.z};
    return {transform_point(axes, offset, (left + right) * .5f), axes};
}

RideHull ride_hull(const RideBody& body, const BoardFrame& board) {
    // G 1009cb10 uses six board points (101c2500) and the two fixed
    // body points created at G 10097cc4 and 10097cf0.
    constexpr std::array corners{vec3(.14f,-.13f,.55f), vec3(-.14f,-.13f,.55f),
                                 vec3(.14f,-.13f,-.55f), vec3(-.14f,-.13f,-.55f),
                                 vec3(.2f,-.13f,0), vec3(-.2f,-.13f,0)};
    RideHull hull;
    for (std::size_t i = 0; i < corners.size(); ++i) {
        const auto world = transform_point(board.rotation, corners[i], board.position);
        hull[i] = ride_local_vector(body.rotation, world - body.position);
    }
    hull[6] = {0, -.1f, 0};
    hull[7] = {0, -.6f, 0};
    return hull;
}

std::optional<SweepHit> sweep_ride_objects(const RideBody& previous, const RideHull& previous_shape,
                                            const RideBody& trial, const RideHull& shape, vec3 velocity,
                                            std::span<const RideObject> objects, RideObstacleCache* cache) {
    const auto middle = vec3((dvec3(previous.position) + dvec3(trial.position)) * .5);
    const auto travel = dvec3(previous.position) - dvec3(trial.position);
    const float radius = float(1.3f + .5 * std::sqrt(double(float(dot_zyx(travel, travel)))));
    std::optional<SweepHit> best;
    const RideObject* winning_tree = nullptr;
    vec3 tree_hit{};
    visit_candidates(objects, middle, radius, cache, [&](const RideObject& object) {
        const auto to_center = dvec3(object.center) - dvec3(middle);
        const double reach = double(radius) + object.radius;
        return dot_zyx(to_center, to_center) < reach * reach;
    }, [&](const RideObject& object) {
        std::array<Segment, 8> rays;
        for (std::size_t i = 0; i < shape.size(); ++i) {
            rays[i].start = object_point(previous, previous_shape[i], object);
            rays[i].end = object_point(trial, shape[i], object);
        }
        float earliest = 1;
        std::size_t index = 0;
        vec3 local_normal{}, local_hit{};
        visit_hits(object, rays, [&](std::size_t i, vec3 normal, vec3 point) {
            const auto& ray = rays[i];
            const auto delta = dvec3(ray.end) - dvec3(ray.start);
            if (dot_zyx(delta, normal) > 0) return;
            // G 10002c41: tiny segments count as immediate hits.
            const auto to_hit = dvec3(point) - dvec3(ray.start);
            const double length = dot_zyx(delta, delta);
            const double fraction = length < .00001f ? 0 :
                std::sqrt(double(float(dot_zyx(to_hit, to_hit)))) * ride_inverse_root(float(length));
            if (fraction < earliest) {
                earliest = float(fraction);
                local_normal = normal;
                if (object.tree_crown) local_hit = point;
                index = i;
            }
        });
        if (earliest >= (best ? best->fraction : 1.f)) return true;
        const auto normal = rotate(object.rotation, local_normal);
        if (dot_zyx(normal, velocity) > 0) return true;
        const vec3 offset(dvec3(shape[index]) * double(earliest) +
                          dvec3(previous_shape[index]) * double(1.f - earliest));
        // G 1009988c saves the winning object. Its callbacks (100d7130,
        // 100e5850) ignore the impulse and use unity gain and the sample rate.
        best = SweepHit{earliest, normal, offset, object.collision_sound};
        winning_tree = object.tree_crown ? &object : nullptr;
        if (winning_tree) tree_hit = local_hit;
        return true;
    });
    if (winning_tree) {
        const auto& crown = *winning_tree->tree_crown;
        const auto normal = dvec3(best->normal);
        const float approach = float(-dot_zyx(normal, velocity) / std::sqrt(dot_zyx(normal, normal)));
        best->tree_impact = TreeImpact{winning_tree->placement, winning_tree->world_point(tree_hit),
                                      crown.low, crown.high, approach};
    }
    return best;
}

bool separate_ride_objects(RideBody& body, vec3& previous, const RideHull& shape,
                           std::span<const RideObject> objects, const HeightField& terrain, RideObstacleCache* cache) {
    vec3 sum(0);
    if (!overlaps_objects(body, shape, objects, terrain, &sum, cache)) return false;
    // G 1009ca47 spills Y² and Z², but keeps X² live through the
    // fallback test. Only the inverse-root argument rounds the sum.
    const double xx = double(sum.x) * sum.x;
    const float yy = sum.y * sum.y, zz = sum.z * sum.z;
    vec3 shift = xx + yy + zz > std::numeric_limits<float>::epsilon() ?
                 vec3(dvec3(sum) * ride_inverse_root(float(xx + (double(yy) + zz)))) : vec3(1, 0, 0);
    shift *= .2f;
    // G 1009b2e5 counts only rejected moves. Bound a malformed mesh that
    // never lets the rider leave, rather than hanging the event loop.
    unsigned rejected = 0;
    for (unsigned tries = 0; rejected < 5; ++tries) {
        if (tries == 512) throw std::runtime_error("Scenery separation did not converge");
        const auto start = body.position;
        body.position += shift;
        if (overlaps_objects(body, shape, objects, terrain, nullptr, cache)) previous += shift;
        else {
            body.position = start;
            shift *= .5f;
            ++rejected;
        }
    }
    return true;
}

glm::vec3 RideObject::world_point(glm::vec3 point) const {
    return transform_point(rotation, point * scale, origin);
}

// G 1000d1f3 calls 3DE 10011500 (EU 100114c0) on all space vertices,
// not just those referenced by faces. An upper update skips the lower
// test on that axis, even for the first vertex.
void RideObject::index_live_mesh(std::span<const vec3> vertices) {
    auto& bounds = spatial_bounds.emplace();
    if (vertices.empty()) {
        bounds.low = bounds.high = origin;
        return;
    }
    for (const auto local : vertices) {
        const auto point = world_point(local);
        for (int axis = 0; axis < 3; ++axis) {
            if (point[axis] > bounds.high[axis]) bounds.high[axis] = point[axis];
            else if (point[axis] < bounds.low[axis]) bounds.low[axis] = point[axis];
        }
    }
    bounds.low -= .2f;
    bounds.high += .2f;
}

RideObjects::RideObjects(const Installation& game, const HeightField& terrain, std::string_view course_config,
                         std::string_view weather, std::uint32_t placement_seed)
    : placement_random_(placement_seed) {
    const auto shared = read_settings(game.require("data/general/object_classes.txt"));
    const auto selected = read_settings(game.require("data/general/" + std::string(weather) + "/object_classes.txt"));
    const ModelAxes axes(game);
    const auto object_offset = object_location_offset(game);
    std::map<std::string, ObjectPrototype> prototypes;
    FenceCatalog catalog;
    for (const auto* definitions : {&shared, &selected})
        for (const auto& entry : *definitions)
            if (folded(entry.name) == "fence_mesh") catalog.add(entry.children);
    std::map<int, FenceModel> fences;
    std::size_t fence_faces = 0;
    std::vector<vec3> melted;
    const auto directory = course_content_directory(resource_key(course_config));
    PlacementMask mask;
    mask.configure(shared);
    mask.configure(selected);
    const auto level = game.files().find(resource_key(directory + std::string(weather) + "/level_data.txt"));
    if (level != game.files().end()) mask.configure(read_settings(level->second));
    std::size_t record = 0;
    auto append = [&](RideObject object) {
        object.placement = record;
        objects_.push_back(object);
    };
    auto append_polygon = [&](RideObject object) {
        auto& blocks = meshes_.back().blocks;
        auto faces = object.triangles;
        blocks.reserve((faces.size() + faces_per_block - 1) / faces_per_block);
        while (!faces.empty()) {
            const auto count = 1 + (faces.size() - 1) % faces_per_block;
            blocks.emplace_back(faces.first(count));
            faces = faces.subspan(count);
        }
        object.blocks = blocks;
        append(object);
    };
    for (const auto& placement : read_settings(game.require(directory + "object_data.txt"))) {
        ++record;
        const auto name = folded(placement.name);
        if (!mask.includes(name, placement.children)) continue;
        if (name == "fence") {
            if (number(placement.children, "safety_spline", 0) != 0) continue;
            FenceLayout layout(placement.children, terrain, object_offset);
            FenceGroup group;
            while (layout.more()) {
                const auto id = catalog.resolve(layout.index());
                if (!id) break;
                const auto& panel = fences.try_emplace(*id, game, axes, catalog.model(*id)).first->second;
                if (!layout.place(panel.dimensions, placement_random_)) break;
                fence_faces += panel.faces.size();
                if (fence_faces > 1'000'000) throw std::runtime_error("Course exceeds fence collision limit");
                if (group.geometry.full()) {
                    if (!group.faces.empty()) append_polygon(group.finish(meshes_.emplace_back().faces));
                    group.geometry = {};
                    group.faces.clear();
                }
                group.append(panel, layout, melted);
            }
            // G 1001dbdd drops an unfinished group without visual faces.
            if (group.geometry.visual_faces && !group.faces.empty())
                append_polygon(group.finish(meshes_.emplace_back().faces));
            continue;
        }
        auto [entry, inserted] = prototypes.try_emplace(name);
        auto& [parts, collision_file, texture_draws] = entry->second;
        if (inserted) {
            constexpr std::pair<const char*, ModelSource> sources[]{
                {"_class", ModelSource::class_part}, {"_mesh", ModelSource::mesh}, {"_2d_mesh", ModelSource::billboard},
            };
            for (const auto& [suffix, source] : sources) {
                const auto key = name + suffix;
                const auto& classes = find_setting(selected, key) ? selected : shared;
                for (const auto& definition : classes) {
                    if (folded(definition.name) != key) continue;
                    // G 100d5244 / 100e5287: even a separate _Mesh block
                    // uses the collision sound from its owning class.
                    if (source == ModelSource::class_part) {
                        auto file = text(definition.children, "collision_sound_file", "");
                        if (!file.empty()) collision_file = *collision_files_.insert(std::move(file)).first;
                    }
                    if (has_texture_animation(definition.children)) ++texture_draws;
                    load_parts(parts, game, axes, definition.children, source, name);
                }
            }
        }
        // G 1004ca53 and 1001f73d use the same stream. A flame without
        // collision still consumes a draw before the next fence is built.
        for (unsigned i = 0; i < texture_draws; ++i) career_random(placement_random_);
        if (parts.empty()) continue;
        const auto& settings = placement.children;
        // G 100d38c0 / 100d3820 shifts the terrain sample, unlike the
        // per-record offset which moves the already grounded model.
        auto location = vector3(settings, "loc") + object_offset;
        location.y = float(ride_surface_height(terrain, location.x, location.z));
        location += vector3(settings, "offset", vec3(0));
        const float scale = number(settings, "uniform_scale", 1);
        if (scale <= 0) throw std::runtime_error("Invalid object scale for " + name);
        const auto matrix = placement_basis(settings);
        const float height = number(settings, "melt_height", 0);
        // All meshes of one placement share its emitter and cooldown.
        const RideSoundEvent sound{.file = collision_file, .source = objects_.size(), .position = location};
        for (auto& part : parts) {
            const ModelPlacement transform(terrain, matrix, location, part.offset, scale, part.enable_melt ? height : 0);
            if (part.bake) {
                append_polygon(bake_object(meshes_.emplace_back().faces, melted, part, transform));
                auto& object = objects_.back();
                object.collision_sound = sound;
                if (part.tree_crown) object.tree_crown = place_crown(*part.tree_crown, transform);
                continue;
            }
            Geometry mesh;
            const bool fitted = part.enable_melt && height != 0;
            if (fitted) {
                melted.clear();
                melted.reserve(part.positions.size());
                for (const auto p : part.positions) melted.push_back(transform.fitted(p));
                mesh = geometry(meshes_.emplace_back(), part, melted);
            } else {
                if (part.shared.triangles.empty())
                    part.shared = geometry(meshes_.emplace_back(), part, part.positions);
                mesh = part.shared;
            }
            // 3DE 10011420/100113c0 scales the space box before taking
            // its midpoint and half-diagonal. G 1000d650 moves the center.
            const vec3 low = mesh.low * scale, high = mesh.high * scale;
            const vec3 center = (low + high) * .5f;
            const dvec3 extent = dvec3(high) - dvec3(center);
            const float radius = std::sqrt(float(dot_zyx(extent, extent)));
            append({transform_point(transform.rotation, center, transform.origin), radius,
                    transform.origin, transform.rotation, scale, mesh.triangles, sound, record, mesh.blocks});
            auto& object = objects_.back();
            object.index_live_mesh(fitted ? melted : part.positions);
            if (part.tree_crown) object.tree_crown = place_crown(*part.tree_crown, transform);
        }
    }
}
} // namespace boarder
