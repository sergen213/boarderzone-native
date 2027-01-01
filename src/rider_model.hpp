#pragma once

#include "replay_clock.hpp"
#include "trajectory.hpp"
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <glm/mat4x4.hpp>
#include <memory>
#include <optional>
#include <string_view>

namespace hr::render {
class IRenderer;
struct DeckOccluder;
}

namespace boarder {
class Installation;
class LiveRide;
class PoseSampler;
class RemoteRider;
struct BoardConfig;
struct BoardSnowMap;
class RiderCoating;
class TextureLibrary;
struct CourseScene;
struct CourseSource;
struct ReviewFrame;
class LightOcclusion;

struct RiderLightPose {
    glm::vec3 origin{0};
    glm::mat3 basis{1};

    static RiderLightPose destination(const Trajectory& path, ReplayPair pair, bool smooth_rider = false) {
        // Smooth Rider looks ahead at named ticks, but a held recovery pose
        // must not borrow lighting or skin detail from across the cut.
        auto next = pair.next;
        if (smooth_rider && pair.current == next && next + 1 < path.points.size() &&
            !recording_cut(path.points, next)) ++next;
        const auto& p = path.points[next];
        return {{p.x, p.y, p.z}, path.orientations[next]};
    }
};

enum class RiderLightOverride { none, one_time };

struct RecordedPreviewPose {
    ReplayPair pair;
    bool flip_output_z;
};

// Upload textures during construction and each skin on its first use.
class RiderModel {
public:
    RiderModel(const Installation& game, hr::render::IRenderer& renderer, TextureLibrary& textures,
               std::string_view player_config, std::string_view animation_file, std::string_view board_config);
    RiderModel(const CourseSource& source, const CourseScene& scene, std::string_view player_config,
               std::string_view board_config, std::vector<ReplayAnimation> animations, glm::vec4 tint);
    RiderModel(const CourseSource& source, const CourseScene& scene, const PoseSampler& rig,
               const BoardConfig& board, bool turn_deck, RiderLightOverride light_override = RiderLightOverride::none);
    ~RiderModel();
    RiderModel(const RiderModel&) = delete;
    RiderModel& operator=(const RiderModel&) = delete;

    double duration() const;
    PoseSampler& recorded_sampler();
    glm::vec2 board_half_extent() const;
    bool uses_live_lighting() const;
    // Upload the optional deck/sole coating before renderer.beginFrame().
    void set_board_snow_coat(const CourseScene& scene, const BoardSnowMap& map);
    // Snow clinging to the clothes. Call before this frame's prepare, which
    // uploads it with the skin; null shows a clean rider.
    void set_snow_coat(const CourseScene& scene, const RiderCoating* coating);
    void set_powder_settle(float depth);
    // Horizontal centre of the prepared local/recorded deck before vertical clearance.
    glm::vec2 snow_footprint() const;
    // Replace a promoted trial ghost without uploading another copy of its mesh.
    void replace_ghost(const Installation& game, std::vector<ReplayAnimation> animations, glm::vec4 tint);
    // Upload all changed poses before queuing the scene. OpenGL mesh updates
    // flush queued draws and would split the riders from the shadow receivers.
    // DAT previews use the named timeline, but draw in replay-local axes.
    std::optional<RecordedPreviewPose> prepare_preview(double seconds);
    void prepare(const Trajectory& path, ReplayPair pair, const CourseScene& scene, const glm::mat4& model,
                 bool smooth_rider = false);
    void prepare(LiveRide& ride, const CourseScene& scene);
    // Refresh on a valid visible sample. Return whether there is a prepared
    // model to draw, including one retained while the latest timestamp is absent.
    bool prepare_remote(PoseSampler& display_rig, const RemoteRider& rider, const CourseScene& scene);
    void prepare_review(PoseSampler& rig, const ReviewFrame& frame, const CourseScene& scene);
    // Query only for a visible, opaque draw, after terrain preparation and powder settle.
    std::optional<hr::render::DeckOccluder> deck_occluder() const;
    // Authored body slot submitted, or no slot for a board alone.
    std::optional<unsigned> draw(LightOcclusion* occlusion = nullptr) const;
    // Enhanced presentation only; fade the submitted materials, not the actor.
    std::optional<unsigned> draw_ghost(float opacity_scale) const;
    glm::vec3 display_origin() const;

private:
    struct Data;
    std::unique_ptr<Data> data_;
};
} // namespace boarder
