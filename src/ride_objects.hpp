#pragma once
#include "board_contact.hpp"
#include "ride_sweep.hpp"
#include "scenery_detail.hpp"
#include <cstdint>
#include <set>

namespace boarder {
using RideTriangle = std::array<glm::vec3, 3>;

struct RideFaceBlock {
    explicit RideFaceBlock(std::span<const RideTriangle> faces);
    std::span<const RideTriangle> triangles;
    SceneryBounds bounds;
};

struct RideObject {
    glm::vec3 center; // World-space broad-phase sphere, not necessarily the origin.
    float radius;
    glm::vec3 origin;
    RideBasis rotation;
    float scale;
    std::span<const RideTriangle> triangles; // Object-local space mesh, in face order.
    RideSoundEvent collision_sound{};
    std::size_t placement = 0; // one-based Object_Data record, zero for unplaced bodies
    // Indexed subsets of triangles, in collision order. Unindexed bodies use one block.
    std::span<const RideFaceBlock> blocks{};
    // Course bodies carry the box used for octant membership. A bare span
    // without boxes is already in query order.
    std::optional<SceneryBounds> spatial_bounds{};
    std::optional<SceneryBounds> tree_crown{};
    glm::vec3 world_point(glm::vec3 point) const;
    void index_live_mesh(std::span<const glm::vec3> vertices);
};

// One rider's ordered octree result, before the per-query sphere filter.
class RideObstacleCache {
public:
    void reset();
    std::span<const RideObject* const> nearby(std::span<const RideObject> objects, glm::vec3 center, float radius);

private:
    std::span<const RideObject> source_;
    std::optional<SceneryBounds> bounds_;
    std::vector<const RideObject*> ordered_;
};

struct RideLegPose;
struct BoardFrame {
    glm::vec3 position;
    RideBasis rotation;
};
BoardFrame board_frame(const RideBody& body, const RideLegPose& feet, glm::vec3 offset, bool reversed);
using RideHull = std::array<glm::vec3, 8>;
RideHull ride_hull(const RideBody& body, const BoardFrame& board);
// Independent observations start with a fresh query. Live queries share the rider's cache.
std::optional<SweepHit> sweep_ride_objects(const RideBody& previous, const RideHull& previous_shape,
                                            const RideBody& trial, const RideHull& shape, glm::vec3 velocity,
                                            std::span<const RideObject> objects, RideObstacleCache* cache = nullptr);
bool inside_ride_object(const RideBody& body, const RideHull& shape, std::span<const RideObject> objects,
                        const HeightField& terrain, RideObstacleCache* cache = nullptr);
bool separate_ride_objects(RideBody& body, glm::vec3& previous_position, const RideHull& shape,
                           std::span<const RideObject> objects, const HeightField& terrain,
                           RideObstacleCache* cache = nullptr);

// G 1009bef0 / 1009cc30. Use the post-integration body. The fourth
// (upper-body) slot is always absent here. The optional out parameter is
// the largest sphere among all objects whose probes have odd parity.
std::array<SceneryContact, 4> ride_object_contacts(const RideBody& body, const BoardProbeHeights& heights,
                                                  std::span<const RideObject> objects,
                                                  RideObstacleCache* cache = nullptr,
                                                  std::optional<float>* selected_radius = nullptr);

// Fitted static HX meshes and spline fences, shared across all riders.
class RideObjects {
public:
    RideObjects(const Installation& game, const HeightField& terrain, std::string_view course_config,
                std::string_view weather, std::uint32_t placement_seed = 1);
    RideObjects(const RideObjects&) = delete;
    RideObjects& operator=(const RideObjects&) = delete;
    RideObjects(RideObjects&&) = default;
    RideObjects& operator=(RideObjects&&) = default;
    std::span<const RideObject> objects() const { return objects_; }
    std::uint32_t seed_after_placement() const { return placement_random_; }

private:
    struct Mesh {
        std::vector<RideTriangle> faces;
        std::vector<RideFaceBlock> blocks;
    };
    std::vector<Mesh> meshes_;
    std::set<std::string> collision_files_; // Stable views across insertion and course moves.
    std::vector<RideObject> objects_;
    std::uint32_t placement_random_;
};
} // namespace boarder
