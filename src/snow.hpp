#pragma once
#include "world.hpp"
#include "board_dust.hpp"
#include "board_trail.hpp"
#include "snow_field.hpp"
#include <array>
#include <optional>

namespace boarder {
class LiveRide;
class PoseSampler;
struct BoardFrame;
glm::vec3 particle_light(const render::SceneParams& camera, glm::vec3 position);
std::uint32_t particle_color(glm::vec3 lighting, float alpha);
void prepare_quads(std::vector<render::Vertex>& vertices, std::vector<std::uint32_t>& indices, unsigned count,
                   std::array<unsigned, 6> corners = {0, 1, 2, 2, 1, 3});

class Snowfall {
public:
    void load(const CourseSource& source, CourseScene& scene, const CourseQuality& quality, int density,
              std::optional<bool> lighting);
    void draw(render::IRenderer& renderer, const CourseScene& scene, SceneryTime time, float wind);
    std::size_t count() const { return field_ ? field_->particles().size() : 0; }
    unsigned visible() const { return visible_; }
    bool illuminated() const { return illuminated_; }

private:
    std::optional<SnowField> field_;
    float size_ = 0;
    unsigned visible_ = 0;
    bool illuminated_ = false;
    std::vector<render::Vertex> vertices_;
    std::vector<std::uint32_t> indices_;
    render::DrawItem snow_;
};
class BoardEffects {
public:
    void load(const CourseSource& source, const CourseScene& scene, bool original_tracks, bool powder,
              float wind, glm::vec2 board_half_extent, PoseSampler* recorded_sampler = nullptr);
    void step(const LiveRide& ride, const SnowCover& cover, bool emitting);
    void seek(const HeightField& grid, const SnowCover& cover, const Trajectory& recording, std::size_t sample);
    void reset();
    BoardEffectStats draw(render::IRenderer& renderer);
private:
    unsigned draw_dust(render::IRenderer& renderer);
    void draw_stream(render::IRenderer& renderer, const SnowStream& stream, BoardEffectStats& stats);
    void load_stream_shadow(const CourseSource& source, const StreamConfig& config);
    unsigned draw_tracks(render::IRenderer& renderer);
    struct Sample {
        DustTrail::Probe powder;
        bool mark;
        explicit operator bool() const { return mark || powder; }
    };
    Sample advance(bool airborne, bool emitting);
    void refresh(Sample sample, const HeightField& grid, const SnowCover& cover, const BoardFrame& board,
                 const TrackPoint& body, glm::vec3 velocity);
    std::optional<BoardTrail> marks_;
    std::vector<render::Vertex> mark_vertices_;
    std::vector<std::uint32_t> mark_indices_;
    render::DrawItem mark_draw_;
    bool marks_dirty_ = false;
    glm::vec2 board_half_extent_{};
    PoseSampler* recorded_sampler_ = nullptr;
    const CourseScene* scene_ = nullptr;
    std::optional<DustTrail> trail_;
    std::optional<DustPool> pool_;
    std::size_t next_sample_ = 0;
    unsigned recoveries_ = 0;
    float crosswind_ = 0;
    std::vector<render::Vertex> vertices_;
    std::vector<std::uint32_t> indices_;
    render::DrawItem powder_;

    struct StripMesh {
        render::DrawItem item;
        std::vector<render::Vertex> vertices;
        std::vector<std::uint32_t> indices;
        unsigned rows = 0, used = 0, count = 0;
        void create(render::IRenderer& renderer, unsigned columns, unsigned cells, const char* label);
        void append(bool first, unsigned row, glm::vec3 position, glm::vec2 uv, std::uint32_t color);
        unsigned submit(render::IRenderer& renderer);
    };
    StripMesh ribbon_, stream_shadow_;
    float shadow_blend_ = 0, shadow_lift_ = 0, sun_intensity_ = 0;
};
} // namespace boarder
