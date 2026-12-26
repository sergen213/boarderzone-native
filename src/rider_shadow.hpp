#pragma once
#include "shadow_projection.hpp"
#include "world.hpp"

namespace boarder {
class LiveRide;
class PoseSampler;
struct BoardFrame;
struct ReplayAnimation;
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
                 double sample, const glm::mat4& world, bool first_person);
    void draw() const;
    unsigned quads() const { return draw_.indexCount / 6; }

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
    std::vector<glm::vec3> points_;
    std::vector<ShadowCorner> corners_;
    std::vector<render::Vertex> vertices_;
    std::vector<std::uint32_t> indices_;

    void project(const CourseScene& scene, glm::vec3 eye, const PoseSampler& rig, const ReplayAnimation& pose,
                 glm::vec3 origin, const glm::mat3& basis, const BoardFrame& board, glm::vec3 board_origin,
                 bool first_person);
};
} // namespace boarder
