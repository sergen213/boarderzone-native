#pragma once

#include "world_config.hpp"
#include <optional>

namespace boarder {
struct DustLaunch {
    glm::vec3 position, velocity;
    float size, growth, alpha, fade_rate;
};

struct DustSource {
    glm::vec3 position, velocity, side, direction, normal;
    float material, cant;
    bool reverse;
};

struct DustEmitter {
    bool enabled = false;
    float interval = 0, minimum_distance = 0;
    glm::vec3 color{0};
    float light_weight = 0;

    static DustEmitter load(const Settings& settings);
    // A packet consumes an interval even if the mover rejects its alpha.
    std::optional<DustLaunch> launch(const DustSource& source);
    void reset() { index_ = 0; }

private:
    float side_amount_ = 0, normal_amount_ = 0, direction_amount_ = 0, velocity_amount_ = 0;
    float speed_coefficient_ = 0, cant_stream_ = 0, stream_length_ = 0, cant_boost_ = 0;
    float size_from_speed_ = 0, minimum_size_ = 0, material_size_weight_ = 0, material_size_coefficient_ = 0;
    float base_growth_ = 0, growth_linearity_ = 0, speed_growth_ = 0, cant_growth_ = 0;
    float material_linearity_ = 0, speed_material_ = 0, cant_material_ = 0, flow_percentage_ = 0, constant_flow_ = 0;
    float minimum_speed_ = 0, maximum_speed_ = 0;
    int positions_ = 1, index_ = 0;
};
} // namespace boarder
