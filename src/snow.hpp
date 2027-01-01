#pragma once
#include "world.hpp"
#include "board_dust.hpp"
#include "board_trail.hpp"
#include "powder_geometry.hpp"
#include "powder_plume.hpp"
#include "snow_field.hpp"
#include <array>
#include <memory>
#include <optional>
#include <unordered_map>

namespace boarder {
class LiveRide;
class RemoteRider;
class PoseSampler;
class RecordedBody;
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

// What every rider's airborne snow reads, one copy per course: the terrain,
// its cover and baked shadows, the displaced ground and the picture's camera
// and lights. Made when the first rider loads; the riders keep it alive.
class PlumeScene {
public:
    static std::shared_ptr<PlumeScene> of(render::IRenderer& renderer, const CourseScene& scene,
                                          const HeightField& terrain, const SnowCover& cover);
    PlumeScene(render::IRenderer& renderer, const CourseScene& scene, const HeightField& terrain,
               const SnowCover& cover);
    PlumeScene(const PlumeScene&) = delete;
    PlumeScene& operator=(const PlumeScene&) = delete;
    ~PlumeScene();
    // Brings the buffers up to this picture. Every rider calls it, and only
    // what changed since the last call travels.
    void update(const CourseScene& scene, const HeightField& terrain, const SnowCover& cover, glm::vec3 wind);
    // One rider's launches, the buffers of the three kernel passes and the
    // vertices and draw command they end in, the capsules snow must not fly
    // through, the plume's clock and the picture's.
    struct Rider {
        render::BufferHandle launches = 0, vertices = 0, posed = 0, groups = 0, command = 0, body = 0;
        glm::uvec2 ticks{};
        unsigned capsules = 0;
    };
    // The passes of kernels/snow_plume.comp, a barrier between each.
    enum class Pass { pose, place, write };
    static constexpr unsigned group_size = 64; // the kernels' local size
    // `range` as the kernel's constants of that pass, over `groups` workgroups.
    void dispatch(bool grains, Pass pass, const Rider& rider, glm::uvec4 range, unsigned groups,
                  render::TextureHandle snow_field) const;
    render::Compute& compute() const { return *compute_; }
    // The draws of every rider, but for their vertices.
    const render::DrawItem& grain_item() const { return grain_item_; }
    const render::DrawItem& clump_item() const { return clump_item_; }

private:
    // A buffer that only grows, for data whose size the course decides.
    struct Store {
        render::BufferHandle buffer = 0;
        std::size_t capacity = 0;
    };
    // A face of the displaced ground, as the kernel reads it.
    struct Face {
        glm::vec4 bounds;
        float prefix_right;
        std::uint32_t slot, pad[2];
    };
    struct Slot {
        std::uint32_t index = 0;
        std::uint64_t seen = 0;
    };
    render::BufferHandle create(std::size_t bytes, std::span<const std::byte> data, const char* label) const;
    void upload(Store& store, std::span<const std::byte> bytes, const char* label);
    void upload_terrain(const CourseScene& scene, const HeightField& terrain);
    void upload_shadows(const CourseScene& scene);
    void upload_cover(const CourseScene& scene, const SnowCover& cover);
    void reserve_faces(std::size_t faces, unsigned rows);
    void upload_ground(const PowderGeometry& ground);

    render::IRenderer* renderer_;
    render::Compute* compute_;
    render::KernelHandle place_kernel_;
    std::array<render::KernelHandle, 2> grain_kernels_{}, clump_kernels_{}; // pose, write
    render::DrawItem grain_item_, clump_item_;
    render::BufferHandle frame_ = 0, gradients_ = 0, shape_ = 0;
    Store terrain_, shadow_grid_, shadow_map_, cover_, faces_, pool_;
    const HeightField* terrain_source_ = nullptr;
    const HeightField* shadow_grid_source_ = nullptr;
    const std::uint8_t* shadow_map_source_ = nullptr;
    const MaterialMap* cover_source_ = nullptr;
    std::vector<std::byte> frame_sent_;
    // The ground's faces stay where they were uploaded: each owns a slot of the
    // pool for as long as the patch holds it unchanged.
    const PowderGeometry* ground_ = nullptr;
    std::uint64_t ground_revision_ = 0, ground_generation_ = 0;
    unsigned face_count_ = 0, face_capacity_ = 0, face_rows_ = 0;
    std::unordered_map<std::uint32_t, Slot> slots_;
    std::vector<std::uint32_t> free_slots_, packed_;
    std::vector<Face> face_records_, faces_sent_;
};

// The airborne grains and clumps of one rider, posed and lit by
// kernels/snow_plume.comp. Their launch rings are mirrored on the GPU, so a
// frame uploads only the new launches.
class PlumePieces {
public:
    PlumePieces() = default;
    PlumePieces(const PlumePieces&) = delete;
    PlumePieces& operator=(const PlumePieces&) = delete;
    ~PlumePieces();

    void create(render::IRenderer& renderer, const PowderPlume& plume, const CourseScene& scene,
                const HeightField& terrain, const SnowCover& cover);
    struct Counts { unsigned clumps = 0, grains = 0; };
    // Records the kernels of one picture and returns the launches given to
    // them: none of a ring whose snow cannot reach the view. Call once a
    // frame, before the draws.
    Counts prepare(const PowderPlume& plume, const CourseScene& scene, const HeightField& terrain,
                   const SnowCover& cover, std::size_t picture_tick, const RiderBodyTick* body = nullptr);
    void draw_clumps() { if (submitted_.clumps) renderer_->draw(clumps_.item); }
    void draw_grains() { if (submitted_.grains) renderer_->draw(grains_.item); }
    // The launches of the last picture that put something on the screen. Only
    // the draw commands know, so this reads them back: for reports, between
    // frames.
    Counts drawn() const;
    // Of the visible launches only, in launch order: one render::Vertex per
    // grain, a copy of clump_shape() per clump.
    render::BufferHandle grain_vertices() const { return grains_.item.vertices; }
    render::BufferHandle clump_vertices() const { return clumps_.item.vertices; }
    // Per launch given to the kernels, for tests: a render::Vertex per grain
    // with colour 0 if invisible; 32 bytes per clump, visible at byte 24.
    render::BufferHandle grain_records() const { return grains_.posed; }
    render::BufferHandle clump_records() const { return clumps_.posed; }
    static std::span<const render::Vertex> clump_shape();

private:
    // Where the launches of one stretch of a ring can carry their snow, without
    // the drift that grows with their age, their fastest speed and ticks.
    struct Bound {
        glm::vec3 low, high;
        float speed;
        std::uint32_t first, last;
    };
    static constexpr std::size_t bound_launches = 1024;
    struct Pieces {
        render::DrawItem item;
        render::BufferHandle launches = 0, posed = 0, groups = 0;
        std::uint64_t uploaded = 0;
        unsigned resets = 0;
        std::vector<Bound> bounds;
    };
    void mirror(Pieces& pieces, std::span<const PowderPlume::Launch> ring, std::uint64_t launched,
                unsigned resets, unsigned capacity, bool grains);

    render::IRenderer* renderer_ = nullptr;
    std::shared_ptr<PlumeScene> scene_;
    Pieces grains_, clumps_;
    // The posed capsules of the picture, as the kernel holds them.
    struct Capsule {
        glm::vec4 from_radius, to;
    };
    render::BufferHandle body_ = 0;
    std::array<Capsule, body_parts> body_sent_{};
    Counts submitted_;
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
              PowderPlume::Detail detail = PowderPlume::Detail::background, RecordedBody* recorded_body = nullptr);
    // rider and imprints: the posed body of this tick, if any.
    void step(const LiveRide& ride, const SnowCover& cover, bool emitting, const DeckSnowContact* support,
              const RiderBodyTick* rider, std::span<const BodyImprint> imprints);
    void step_remote(const HeightField& grid, const SnowCover& cover, const RemoteRider& remote, bool leaving,
                     const RiderBodyTick* rider, std::span<const BodyImprint> imprints);
    void step_review(const HeightField& grid, const SnowCover& cover, const PoseSampler& rig,
                     const ReviewFrame& frame, bool emitting, bool reversing, float dispatch_time,
                     RecordedBody* rider);
    void present();
    void reposition();
    void seek(const HeightField& grid, const SnowCover& cover, const Trajectory& recording, std::size_t sample);
    void reset();
    // Submit original marks before the rider; keep airborne effects after it.
    unsigned draw_board_trail(render::IRenderer& renderer);
    BoardEffectStats draw(render::IRenderer& renderer, unsigned trail_segments);
    // Adds the grains and clumps the last draw() showed to its statistics.
    // Waits for the GPU: call for a report, between frames.
    void count_drawn(BoardEffectStats& stats) const;
    PowderPlume* powder_plume() { return plume_ ? &*plume_ : nullptr; }
private:
    unsigned draw_dust(render::IRenderer& renderer);
    void load_plume(const CourseSource& source, float wind, PowderPlume::Detail detail);
    void draw_plume(render::IRenderer& renderer, BoardEffectStats& stats);
    void step_plume(const HeightField& grid, const SnowCover& cover, const BoardFrame& board,
                    const TrackPoint& body, glm::vec3 velocity, bool airborne, const RiderBodyTick* rider,
                    std::span<const BodyImprint> imprints, const DeckSnowContact* support = nullptr);
    void seek_plume(const HeightField& grid, const SnowCover& cover, const PoseSampler& rig,
                    const Trajectory& recording, std::size_t tick, RecordedBody* rider);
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
    RecordedBody* recorded_body_ = nullptr;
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
    std::optional<RiderBodyTick> plume_body_; // The posed body of the plume's newest tick.
    detail::PlumePieces pieces_;
    PlumeMesh mist_;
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
