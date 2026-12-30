#pragma once
#include "world.hpp"
#include "graphics_quality.hpp"
#include "powder_field.hpp"
#include "powder_plume.hpp"
#include "trajectory.hpp"
#include <array>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace boarder {
inline constexpr std::array<glm::vec4, 5> ghost_colors{{{1.f, 0.3f, 0.05f, 0.88f}, {0.2f, 1.f, 0.5f, 0.88f},
    {0.2f, 0.4f, 1.f, 0.88f}, {0.95f, 0.15f, 0.7f, 0.88f}, {1.f, 0.85f, 0.2f, 0.88f}}};

class PoseSampler;
struct RecordedDeck {
    PoseSampler* rig = nullptr;
    glm::vec2 half_extent{.14f, .55f};
    bool smooth = false;
};

// Static strips are built once. A seek changes the indexed range, never the surface.
class ReplayMarks {
public:
    void load(const CourseSource& source, const Trajectory& recording, const GroundSurface* surface,
              unsigned palette = 0, bool wobble_snow = false, RecordedDeck deck = {});
    // sample is the recording's 100 Hz presentation cursor.
    void press(PowderField& field, double sample) const;
    unsigned draw(render::IRenderer& renderer, double sample) const;
    glm::vec4 color() const { return strip_.material.color; }
private:
    render::DrawItem strip_;
    struct End { unsigned indices, segments; };
    std::vector<End> ends_;
    std::vector<SnowStroke> strokes_;
    bool ground_ = false;
};

class LiveRide;
class RemoteRider;
struct ReviewFrame;
struct RiderTrailStats;
struct PersistentTrackChunk : ScenePart {
    unsigned segments = 0;
};
// Record contact on simulation ticks, upload only the changed end of the
// trail on presentation frames. The course owns all mesh handles.
class LiveSnow {
public:
    LiveSnow(const CourseSource& source, const CourseScene& scene, BoardTracks tracks, bool powder, float wind,
             glm::vec2 board_half_extent, const PoseSampler* rider_trail_rig, PowderPlume::Detail detail);
    ~LiveSnow();
    void reset(const ReviewFrame* review = nullptr, PoseSampler* review_rig = nullptr);
    void reposition();
    void step(LiveRide& ride);
    void step(const LiveRide& ride, bool emitting, const glm::mat4* drawn_deck = nullptr);
    void step_review(const PoseSampler& rig, const ReviewFrame& frame, bool reversing, float dispatch_time);
    void step_remote(const RemoteRider& remote, bool visible_before);
    std::optional<glm::vec2> deck_support() const;
    // Align live steps with the field clock. Review stamps already use raw recording ticks.
    void press(PowderField& field, double tick) const;
    void present();
    std::span<const PersistentTrackChunk> prepare_tracks();
    PowderPlume* powder_plume();
    unsigned draw_board_trail();
    RiderTrailStats draw_rider_trails();
    BoardEffectStats draw_effects(unsigned trail_segments);
private:
    struct Data;
    std::unique_ptr<Data> data_;
};
} // namespace boarder
