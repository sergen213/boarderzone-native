#pragma once
#include "world.hpp"
#include "board_dust.hpp"
#include "board_trail.hpp"
#include "powder_plume.hpp"
#include "snow_field.hpp"
#include <array>
#include <optional>

namespace boarder {
class LiveRide;
class RemoteRider;
class PoseSampler;
struct BoardFrame;
struct DeckSnowContact;
struct ReviewFrame;
struct TrailPose;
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
    render::DrawItem snow_;
};

namespace detail {
class TrailDrawing {
public:
    TrailDrawing() = default;
    TrailDrawing(const TrailDrawing&) = delete;
    TrailDrawing& operator=(const TrailDrawing&) = delete;
    ~TrailDrawing();

    void create(render::IRenderer& renderer, const TrailSettings& settings, render::Material material, const char* label);
    void invalidate() { dirty_ = true; }
    void reset() { dirty_ = false; draw_.indexCount = 0; }
    unsigned submit(render::IRenderer& renderer, const CourseScene& scene, const BoardTrail& trail);

private:
    render::IRenderer* renderer_ = nullptr;
    render::DrawItem draw_;
    std::vector<render::Vertex> vertices_;
    std::vector<std::uint32_t> indices_;
    bool dirty_ = false;
};

class BoardMarks {
public:
    BoardMarks(const CourseSource& source, glm::vec2 half_extent);
    void reset();
    void reposition();
    void close();
    bool due() { return history_.due(); }
    void sample(const HeightField& grid, const SnowCover& cover, glm::vec3 center, const glm::mat3& axes, BoardSlip slip);
    unsigned draw(render::IRenderer& renderer, const CourseScene& scene);

private:
    BoardMarks(const CourseSource& source, glm::vec2 half_extent, const Settings& settings);
    BoardTrail history_;
    TrailDrawing drawing_;
    glm::vec2 half_extent_;
};
} // namespace detail

struct RiderTrailStats {
    unsigned hand_segments = 0, body_segments = 0, board_segments = 0;
};

class RiderTrails {
public:
    void load(const CourseSource& source, const CourseScene& scene, std::optional<glm::vec2> board_half_extent = {});
    void reset();
    void reposition();
    void set_visible(bool visible);
    bool sample_due();
    bool board_due();
    void sample(const HeightField& grid, const SnowCover& cover, const TrailPose& pose);
    void sample_board(const HeightField& grid, const SnowCover& cover, const BoardFrame& board,
                      const TrackPoint& body, glm::vec3 velocity);
    RiderTrailStats draw(render::IRenderer& renderer);

private:
    enum { left_hand, right_hand, body };
    struct Strip {
        std::optional<BoardTrail> history;
        detail::TrailDrawing drawing;
    };
    std::array<Strip, 3> strips_;
    std::optional<detail::BoardMarks> board_;
    const CourseScene* scene_ = nullptr;
    bool visible_ = true;
};

class BoardEffects {
public:
    void load(const CourseSource& source, const CourseScene& scene, bool original_tracks, bool powder,
              float wind, glm::vec2 board_half_extent, PoseSampler* recorded_sampler = nullptr,
              PowderPlume::Detail detail = PowderPlume::Detail::background);
    void step(const LiveRide& ride, const SnowCover& cover, bool emitting, const DeckSnowContact* support);
    void step_remote(const HeightField& grid, const SnowCover& cover, const RemoteRider& remote, bool leaving);
    void step_review(const HeightField& grid, const SnowCover& cover, const PoseSampler& rig,
                     const ReviewFrame& frame, bool emitting, bool reversing, float dispatch_time);
    void present();
    void reposition();
    void seek(const HeightField& grid, const SnowCover& cover, const Trajectory& recording, std::size_t sample);
    void reset();
    // Submit original marks before the rider; keep airborne effects after it.
    unsigned draw_board_trail(render::IRenderer& renderer);
    BoardEffectStats draw(render::IRenderer& renderer, unsigned trail_segments);
    PowderPlume* powder_plume() { return plume_ ? &*plume_ : nullptr; }
private:
    unsigned draw_dust(render::IRenderer& renderer);
    void load_plume(const CourseSource& source, float wind, PowderPlume::Detail detail);
    void draw_plume(render::IRenderer& renderer, BoardEffectStats& stats);
    void step_plume(const HeightField& grid, const SnowCover& cover, const BoardFrame& board,
                    const TrackPoint& body, glm::vec3 velocity, bool airborne, const DeckSnowContact* support = nullptr);
    void seek_plume(const HeightField& grid, const SnowCover& cover, const PoseSampler& rig,
                    const Trajectory& recording, std::size_t tick);
    PowderContact plume_contact(const HeightField& grid, const BoardFrame& board, const TrackPoint& body,
                                glm::vec3 velocity, bool airborne, const DeckSnowContact* support = nullptr) const;
    void draw_stream(render::IRenderer& renderer, const SnowStream& stream, BoardEffectStats& stats);
    void load_stream_shadow(const CourseSource& source, const StreamConfig& config);
    struct Sample {
        DustTrail::Probe powder;
        bool mark;
        explicit operator bool() const { return mark || powder; }
    };
    Sample advance(bool airborne, bool emitting, float dispatch_time = .01f);
    void refresh(Sample sample, const HeightField& grid, const SnowCover& cover, const BoardFrame& board,
                 const TrackPoint& body, glm::vec3 velocity);
    std::optional<detail::BoardMarks> marks_;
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

    struct PlumeMesh {
        render::DrawItem item;
        std::vector<render::Vertex> vertices;
        std::size_t index_capacity = 0;
        void create(render::IRenderer& renderer, const char* label, std::span<const std::uint32_t> indices);
        void submit(render::IRenderer& renderer, std::size_t vertex_count, std::size_t index_count);
    };
    std::optional<PowderPlume> plume_;
    PlumeMesh clumps_, grains_, mist_;
    float grain_drift_speed_bound_ = 0;
    const HeightField* plume_grid_ = nullptr;
    const SnowCover* plume_cover_ = nullptr;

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
