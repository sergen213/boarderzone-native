#include "stream_column.hpp"
#include "ride_forces.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace boarder {
namespace {
bool finite(glm::vec3 v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}
} // namespace

StreamConfig StreamConfig::load(const Settings& settings) {
    // G 1011A240 registers the defaults. Bound the native pool before allocation.
    const auto parameter = [&](std::string_view name, float fallback, float low = 0, float high = 10) {
        const float value = number(settings, name, fallback);
        if (value < low || value > high) throw std::runtime_error("Invalid stream parameter: " + std::string(name));
        return value;
    };
    const auto count = [&](std::string_view name, float fallback, float low, float high) {
        const float value = parameter(name, fallback, low, high);
        if (std::trunc(value) != value) throw std::runtime_error("Invalid stream count: " + std::string(name));
        return unsigned(value);
    };
    StreamConfig config;
    config.enabled = number(settings, "thingie_enabled", 1) != 0;
    config.color = vector3(settings, "snow_color", glm::vec3(1));
    if (glm::any(glm::lessThan(config.color, glm::vec3(0))) || glm::any(glm::greaterThan(config.color, glm::vec3(1))))
        throw std::runtime_error("Invalid stream parameter: snow_color");
    config.light_weight = parameter("snow_lightning_coef", .2f, 0, 1);
    config.max_columns = count("max_columns", 25, 2, 32768);
    config.rows = count("rows", 6, 1, 32767);
    if (config.max_columns * (config.rows + 1) > 65536) throw std::runtime_error("Too many stream vertices");
    config.threshold = parameter("stream_emitting_threshold", .05f, 0, 100);
    config.gravity_step = parameter("gravity_hack", 1.3f, -10);
    config.gravity = parameter("gravity_constant", .2f, -10);
    config.gravity_start = parameter("gravity_start_coef", 1, -10);
    config.resistance = parameter("resistance_constant", 1);
    config.side_amount = parameter("board_side_normal_amount", .5f);
    config.normal_amount = parameter("ground_normal_amount", .5f);
    config.direction_amount = parameter("board_direction_amount", .5f, -10);
    config.velocity_amount = parameter("velocity_direction_amount", 0, -10);
    config.cant_weight = parameter("canting_stream_percentage", 1, 0, 1);
    config.cant_length = parameter("canting_stream_len", 2);
    config.speed = parameter("speed_coef", 1);
    config.top_fade = parameter("top_grad_decrease", .45f);
    config.bottom_fade = parameter("bottom_grad_decrease", .65f);
    config.interval = parameter("max_distance", .05f, .01f);
    config.cant_boost = parameter("canting_boost", 1.5f);
    config.min_speed = parameter("min_speed_ramp", 3, 0, 100);
    config.max_speed = parameter("max_speed_ramp", 5, 0, 100);
    if (config.min_speed >= config.max_speed) throw std::runtime_error("Invalid stream speed ramp");
    config.acceleration = parameter("speed_accel", 1, -10);
    config.texture_columns = count("texture_columns", 7, 1, 16384);
    config.texture_rows = count("texture_rows", 7, 1, 16384);
    return config;
}

std::optional<StreamOpacity> StreamConfig::launch(const DustSource& source, std::span<StreamPoint> points) const {
    if (!enabled || points.size() != rows + 1 || !finite(source.position) ||
        !std::isfinite(source.cant) || !std::isfinite(source.material)) return std::nullopt;
    const auto v = source.velocity;
    const double norm = double(v.x) * v.x + double(v.y) * v.y + double(v.z) * v.z;
    if (!(norm <= std::numeric_limits<float>::max())) return std::nullopt;
    const float squared = float(norm);
    // G 101199C0 ramps the magnitude before the second square root. Unlike
    // dust, the stream uses the material directly, without material_coef.
    double magnitude = std::sqrt(double(squared));
    if (magnitude < max_speed)
        magnitude *= std::max(magnitude - min_speed, 0.0) / (double(max_speed) - min_speed);
    const float cant = std::min(1.f, std::abs(source.cant) * cant_boost);
    const double length = double(cant_length) * cant_weight * cant + (1.0 - cant_weight);
    const double strength = std::sqrt(magnitude) * speed * length * source.material;
    if (strength < threshold || strength > std::numeric_limits<float>::max()) return std::nullopt;

    auto stream = side_amount * source.side + (source.reverse ? direction_amount : -direction_amount) * source.direction
                + normal_amount * source.normal;
    if (velocity_amount != 0) {
        // The original fallback tests the component sum, not the length.
        const auto direction = double(v.z) + v.y + v.x == 0 ? glm::vec3(1, 0, 0) : v * float(ride_inverse_root(squared));
        stream += velocity_amount * direction;
    }
    stream *= float(strength);
    // Check the largest absolute phase before writing any point in the slot.
    const float last = float(rows) * acceleration + .5f;
    if (!finite(stream * std::max(.5f, std::abs(last)))) return std::nullopt;
    const double inverse_rows = 1.0 / rows;
    for (unsigned i = 0; i <= rows; ++i) {
        const auto scaled = stream * (float(i) * acceleration + .5f);
        points[i] = {{float(scaled.x * inverse_rows), float(scaled.y * inverse_rows), float(scaled.z * inverse_rows)},
                     source.position};
    }
    const float bottom = cant * source.material;
    return StreamOpacity{bottom, .7f * bottom + .3f};
}

void StreamConfig::move(StreamOpacity& opacity, std::span<StreamPoint> points, float dt) const {
    if (points.size() != rows + 1) throw std::invalid_argument("Wrong stream column size");
    if (!std::isfinite(opacity.bottom) || !std::isfinite(opacity.top))
        throw std::invalid_argument("Non-finite stream opacity");
    // G 10119033 / EU 10118f93: subtract the live product before rounding
    // the opacity. Its last positive remainder keeps the strip alive.
    opacity.bottom = float(std::max(0.0, opacity.bottom - double(bottom_fade) * dt));
    opacity.top = float(std::max(0.0, opacity.top - double(top_fade) * dt));
    double gravity_delta = double(gravity) * gravity_start * dt;
    const float gravity_increment = float(double(gravity) * gravity_step * dt);
    const float drag = resistance * dt;
    const double travel = (1.0 + .5 * resistance) * dt;
    for (auto& point : points) {
        auto& v = point.velocity;
        auto& p = point.position;
        // G 10119100 / EU 10119060: round the X and Y changes but keep Z
        // live, both when moving with the old velocity and when applying drag.
        p.x += float(v.x * travel);
        p.y += float(v.y * travel);
        p.z = float(p.z + v.z * travel);
        v.x -= float(double(v.x) * drag);
        v.y -= float(double(v.y) * drag);
        v.z = float(v.z - double(v.z) * drag);
        v.y = float(v.y + gravity_delta);
        gravity_delta += gravity_increment;
        if (!finite(p) || !finite(v)) throw std::runtime_error("Non-finite stream point");
    }
}
} // namespace boarder
