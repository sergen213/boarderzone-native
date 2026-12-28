#pragma once
#include "dust_launch.hpp"
#include <span>

namespace boarder {
// G 10119d42: the launch point fans out into rows + 1 moving points.
struct StreamPoint {
    glm::vec3 velocity, position;
};

struct StreamOpacity {
    float bottom, top;
};

struct StreamConfig {
    bool enabled;
    unsigned max_columns, rows, texture_columns, texture_rows;
    glm::vec3 color;
    float light_weight, interval;
    float threshold, min_speed, max_speed, speed, acceleration, cant_boost;
    float side_amount, normal_amount, direction_amount, velocity_amount, cant_weight, cant_length;
    float gravity, gravity_start, gravity_step, resistance, top_fade, bottom_fade;

    static StreamConfig load(const Settings& settings);
    std::optional<StreamOpacity> launch(const DustSource& source, std::span<StreamPoint> points) const;
    void move(StreamOpacity& opacity, std::span<StreamPoint> points, float dt) const;
};
} // namespace boarder
