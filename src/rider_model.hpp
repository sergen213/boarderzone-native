#pragma once

#include "world.hpp"
#include "replay_animation.hpp"
#include <memory>
#include <optional>
#include <string_view>

namespace boarder {
class LiveRide;
class PoseSampler;
struct Trajectory;

// Upload textures during construction and each skin on its first use.
class RiderModel {
public:
    RiderModel(const Installation& game, render::IRenderer& renderer, TextureLibrary& textures,
               std::string_view player_config, std::string_view animation_file, std::string_view board_config);
    RiderModel(const CourseSource& source, std::string_view player_config, std::string_view board_config,
               std::vector<ReplayAnimation> animations, glm::vec4 tint);
    RiderModel(const CourseSource& source, const LiveRide& ride, bool turn_deck);
    ~RiderModel();
    RiderModel(const RiderModel&) = delete;
    RiderModel& operator=(const RiderModel&) = delete;

    double duration() const;
    PoseSampler& recorded_sampler();
    glm::vec2 board_half_extent() const;
    // Replace a promoted trial ghost without uploading another copy of its mesh.
    void replace_ghost(const Installation& game, std::vector<ReplayAnimation> animations, glm::vec4 tint);
    // Upload all changed poses before queuing the scene. OpenGL mesh updates
    // flush queued draws and would split the riders from the shadow receivers.
    void prepare_preview(double seconds);
    void prepare(const Trajectory& path, double sample, const CourseScene& scene, const glm::mat4& model);
    void prepare(LiveRide& ride, const CourseScene& scene, bool placed_light);
    // Authored body slot submitted, or no slot for a board alone.
    std::optional<unsigned> draw(LightOcclusion* occlusion = nullptr) const;

private:
    struct Data;
    std::unique_ptr<Data> data_;
};
} // namespace boarder
