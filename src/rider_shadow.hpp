#pragma once
#include "shadow_projection.hpp"
#include "world.hpp"

namespace boarder {
class LiveRide;
class PoseSampler;
class RemoteRider;
struct BoardFrame;
struct LiveFrame;
struct ReplayAnimation;
struct ReviewFrame;
struct Trajectory;

// The course owns the textures and the renderer owns the dynamic mesh, as
// for board tracks. No simulation time advances while preparing this draw.
class RiderShadow {
public:
    void load(const CourseSource& source, const CourseScene& scene, const PoseSampler& rig, glm::vec2 half_extent);
    bool enabled() const { return draw_.mesh != 0; }
    void hide() { draw_.indexCount = 0; }
    void prepare(const CourseScene& scene, glm::vec3 eye, const LiveRide& ride, bool first_person = false);
    void prepare(const CourseScene& scene, glm::vec3 eye, PoseSampler& rig, const Trajectory& path,
                 double sample, bool first_person);
    void prepare_review(const CourseScene& scene, glm::vec3 eye, const PoseSampler& rig,
                        const ReviewFrame& frame, bool first_person = false);
    void observe_rival_visibility(bool visible, unsigned recovery_generation);
    void prepare_rival(const CourseScene& scene, glm::vec3 eye, const PoseSampler& rig, const ReplayAnimation& pose,
                       const LiveFrame& frame, glm::vec3 paint_origin, const BoardFrame& board);
    // Cone transitions change submission even between paints; the mesh stays mounted.
    void observe_remote_visibility(bool visible) { remote_visible_ = visible; }
    void prepare_remote(const CourseScene& scene, glm::vec3 eye, const PoseSampler& rig, const RemoteRider& remote);
    void draw() const;
    unsigned quads() const { return remote_visible_ ? draw_.indexCount / 6 : 0; }

private:
    struct Level {
        std::vector<unsigned> markers;
        std::vector<ShadowLink> links;
        unsigned max_lights;
        render::TextureHandle mask;
    };
    std::vector<Level> levels_;
    std::array<float, 5> distance_squared_{};
    glm::vec3 sun_color_{};
    glm::vec2 half_extent_{};
    const HeightField* grid_ = nullptr;
    render::IRenderer* renderer_ = nullptr;
    render::DrawItem draw_;
    enum class RivalProjection { normal, hidden, shadow_only };
    RivalProjection rival_projection_ = RivalProjection::normal;
    unsigned rival_recovery_generation_ = 0;
    bool remote_visible_ = true;
    std::vector<glm::vec3> points_;
    std::vector<ShadowCorner> corners_;
    std::vector<render::Vertex> vertices_;
    std::vector<std::uint32_t> indices_;

    void project(const CourseScene& scene, glm::vec3 eye, const PoseSampler& rig, const ReplayAnimation& pose,
                 const ShadowPlacement& placement, const BoardFrame& board, bool force_projected_sun);
};
} // namespace boarder
