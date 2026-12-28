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

namespace hr::render { class IRenderer; }

namespace boarder {
class Installation;
class LiveRide;
class PoseSampler;
class RemoteRider;
struct BoardConfig;
class TextureLibrary;
struct CourseScene;
struct CourseSource;
struct ReviewFrame;
class LightOcclusion;

struct RiderLightPose {
    glm::vec3 origin{0};
    glm::mat3 basis{1};

    static RiderLightPose destination(const Trajectory& path, ReplayPair pair, bool smooth_rider = false) {
        // Classic uses the visible destination. Smooth Rider keeps its previous
        // lighting and LOD look-ahead even at an exact named tick.
        const auto next = smooth_rider && pair.current == pair.next && pair.next < path.points.size() - 1
            ? pair.next + 1 : pair.next;
        const auto& p = path.points[next];
        return {{p.x, p.y, p.z}, path.orientations[next]};
    }
};

enum class RiderLightOverride { none, one_time };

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
    // Replace a promoted trial ghost without uploading another copy of its mesh.
    void replace_ghost(const Installation& game, std::vector<ReplayAnimation> animations, glm::vec4 tint);
    // Upload all changed poses before queuing the scene. OpenGL mesh updates
    // flush queued draws and would split the riders from the shadow receivers.
    void prepare_preview(double seconds);
    void prepare(const Trajectory& path, ReplayPair pair, const CourseScene& scene, const glm::mat4& model,
                 bool smooth_rider = false);
    void prepare(LiveRide& ride, const CourseScene& scene);
    // Refresh on a valid visible sample. Return whether there is a prepared
    // model to draw, including one retained while the latest timestamp is absent.
    bool prepare_remote(PoseSampler& display_rig, const RemoteRider& rider, const CourseScene& scene);
    void prepare_review(PoseSampler& rig, const ReviewFrame& frame, const CourseScene& scene);
    // Authored body slot submitted, or no slot for a board alone.
    std::optional<unsigned> draw(LightOcclusion* occlusion = nullptr) const;

private:
    struct Data;
    std::unique_ptr<Data> data_;
};
} // namespace boarder
