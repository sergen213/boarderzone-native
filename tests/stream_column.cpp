#include "stream_column.hpp"

#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace boarder;
using glm::vec3;

void require(bool condition, const char* reason) {
    if (!condition) throw std::runtime_error(reason);
}

bool near(float a, float b) { return std::abs(a - b) < .00001f; }

void fan() {
    const auto config = StreamConfig::load(parse_settings("stream", R"(
        max_distance=.07; snow_color={.25,.75,1}; snow_lightning_coef=.4;
        rows=6; speed_accel=2; velocity_direction_amount=.25;
        canting_stream_percentage=.5; canting_stream_len=3; canting_boost=2;
        material_coef=0; stream_emitting_threshold=4;
    )"));
    require(config.interval == .07f && config.color == vec3(.25f, .75f, 1) && config.light_weight == .4f,
            "Wrong stream interval or lighting");
    DustSource source{{1, 2, 3}, {0, 0, 16}, {1, 0, 0}, {0, 0, 1}, {0, 1, 0}, .5f, -.75f, false};
    StreamPoint points[7];
    const auto opacity = config.launch(source, points).value();
    require(near(opacity.bottom, .5f) && near(opacity.top, .65f), "Wrong cant saturation or gradient order");
    for (unsigned i = 0; i <= 6; ++i) {
        const float phase = (2.f * float(i) + .5f) / 6.f;
        const auto velocity = points[i].velocity;
        require(points[i].position == source.position && near(velocity.x, 2 * phase) &&
                near(velocity.y, 2 * phase) && near(velocity.z, -phase), "Wrong row phase or board sign");
    }
    source.material = .499f;
    require(!config.launch(source, points) && near(points[6].velocity.z, -12.5f / 6),
            "Subthreshold source overwrote a slot");
    source.reverse = true;
    source.material = 1.5f;
    const auto reverse = config.launch(source, points).value();
    require(near(points[0].velocity.z, .75f) && near(reverse.bottom, 1.5f) && near(reverse.top, 1.35f),
            "Reverse board sign or premature opacity clamp");
}

void ramp() {
    const auto config = StreamConfig::load(parse_settings("stream", R"(
        rows=1; max_columns=2; board_side_normal_amount=1; board_direction_amount=0;
        ground_normal_amount=0; velocity_direction_amount=1; canting_boost=1;
        min_speed_ramp=3; max_speed_ramp=5;
    )"));
    StreamPoint points[2];
    DustSource source{{}, {0, 0, 3}, {1, 0, 0}, {}, {}, 1, -.5f, false};
    require(!config.launch(source, points), "Lower ramp endpoint still emits");
    source.velocity.z = 4;
    const auto gradients = config.launch(source, points).value();
    require(near(gradients.bottom, .5f) && near(points[0].velocity.x, .5f * std::sqrt(2.f)) &&
            near(points[1].velocity.z, 1.5f * std::sqrt(2.f)), "Ramp belongs inside the second root");
    source.velocity.z = 5;
    require(config.launch(source, points) && near(points[1].velocity.x, 1.5f * std::sqrt(5.f)),
            "Upper ramp endpoint did not reach full speed");
    source.velocity = {0, -4, 4};
    require(config.launch(source, points) && near(points[0].velocity.x, std::sqrt(std::sqrt(32.f))) &&
            points[1].velocity.z == 0, "Zero-sum velocity must use the X direction");
}

void motion() {
    const auto config = StreamConfig::load(parse_settings("stream", R"(
        rows=2; gravity_hack=3; gravity_constant=-2; gravity_start_coef=.5;
        resistance_constant=2; top_grad_decrease=1; bottom_grad_decrease=2;
    )"));
    StreamOpacity opacity{.015f, .1f};
    StreamPoint points[3];
    for (auto& point : points) point = {{10, 1, -5}, {1, 2, 3}};
    config.move(opacity, points, .01f);
    require(opacity.bottom == 0 && near(opacity.top, .09f), "Independent gradient decay or zero floor");
    for (unsigned i = 0; i <= 2; ++i) {
        const auto& p = points[i];
        require(near(p.position.x, 1.2f) && near(p.position.y, 2.02f) && near(p.position.z, 2.9f),
                "Travel must precede drag and gravity");
        require(near(p.velocity.x, 9.8f) && near(p.velocity.y, .97f - .06f * float(i)) && near(p.velocity.z, -4.9f),
                "Wrong signed gravity, per-row increment or drag");
    }
}

void motion_rounding() {
    const auto config = StreamConfig::load(parse_settings("stream", R"(
        rows=6; resistance_constant=6;
        gravity_constant=.5; gravity_start_coef=.1; gravity_hack=1.16;
    )"));
    StreamOpacity opacity{1, 1};
    StreamPoint points[7];
    for (auto& point : points) point = {{0, 0, 0}, {0, 0, 0}};
    points[0] = {vec3(1.0625f), vec3(-0x1.5c28f6p-5f)};

    config.move(opacity, points, .01f);

    require(points[0].position == vec3(0, 0, -0x1.8p-30f), "Only the live Z travel should leave a residual");
    require(points[0].velocity.x == 0x1.ff5c28p-1f && points[0].velocity.z == 0x1.ff5c2ap-1f,
            "Z drag rounded the change instead of the resulting velocity");
    require(points[5].velocity.y == 0x1.e353f8p-6f, "Gravity rounded the accumulator between rows");
}

void limits() {
    for (const char* input : {"max_columns=1;", "rows=0;", "rows=1.5;", "max_columns=32768; rows=2;",
                              "max_columns=65536; rows=65535;", "texture_columns=0;", "texture_rows=16385;",
                              "min_speed_ramp=5;", "max_speed_ramp=2;", "max_distance=0;", "snow_color={1,2,0};",
                              "resistance_constant=-1;", "speed_coef=1e30;", "bottom_grad_decrease=-1;"}) {
        try {
            StreamConfig::load(parse_settings("stream", input));
        } catch (const std::runtime_error&) {
            continue;
        }
        throw std::runtime_error(input);
    }
    const auto config = StreamConfig::load(parse_settings("stream", R"(
        rows=1; max_columns=32768; texture_columns=16384; texture_rows=1;
    )"));
    DustSource source{{}, {16, 0, 0}, {1, 0, 0}, {}, {}, 1, 1, false};
    StreamPoint points[2];
    require(config.launch(source, points) && !config.launch(source, std::span(points).first(1)),
            "Exact vertex limit or incomplete column");
    source.material = std::numeric_limits<float>::max();
    require(!config.launch(source, points), "Overflowing strength");
    source.material = 1;
    source.side.x = std::numeric_limits<float>::infinity();
    require(!config.launch(source, points), "Infinite side vector");
    source.side.x = 1;
    source.position.x = std::numeric_limits<float>::quiet_NaN();
    require(!config.launch(source, points), "Invalid origin");
    source.position.x = 1;
    source.velocity.x = std::numeric_limits<float>::max();
    require(!config.launch(source, points), "Overflowing speed");
    StreamOpacity opacity{1, 1};
    points[1].position.x = points[1].velocity.x = std::numeric_limits<float>::max();
    try {
        config.move(opacity, points, .01f);
    } catch (const std::runtime_error&) {
        return;
    }
    throw std::runtime_error("Overflowing motion reached the mesh");
}
} // namespace

int main() try {
    fan();
    ramp();
    motion();
    motion_rounding();
    limits();
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
