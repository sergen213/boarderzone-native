#include "dust_launch.hpp"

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

void stream() {
    auto emitter = DustEmitter::load(parse_settings("dust", R"(
        emit_time=.06; min_distance=.125; snow_color={.5,.25,1}; snow_lightning_percentage=.6;
        board_side_normal_amount=2; ground_normal_amount=.5; board_direction_amount=1;
        velocity_direction_amount=1; speed_coefficient=2; canting_stream_percentage=.5;
        canting_stream_length=3; canting_boost=2; number_of_positions=2;
        minimum_position_speed_coefficient=.1; maximum_position_speed_coefficient=.4;
        initial_size_from_speed=.25; minimum_size=.3; mat_amount_to_initial_size=1;
        mat_amount_initial_size_coef=2; base_growth=.3; speed_growth_rate=.5;
        dust_growth_speed_coef_linearity=.75; canting_growth=.5;
        dust_material_speed_coef_linearity=1; speed_material_amount=.1; canting_material_amount=.8;
        material_flow_percentage=.2; constant_material_flow=.05;
    )"));
    require(emitter.interval == .06f && emitter.minimum_distance == .125f &&
            emitter.color == vec3(.5f, .25f, 1) && emitter.light_weight == .6f, "Emitter timing or lighting");
    DustSource source{{1, 2, 3}, {0, 0, 16}, {1, 0, 0}, {0, 0, 1}, {0, 1, 0}, .5f, -.25f, false};
    const auto first = emitter.launch(source).value();
    require(first.velocity == vec3(2.5f, .625f, 0), "Forward direction cancellation or first speed");
    require(first.position.x == 1 && near(first.position.y, 1.545f) && first.position.z == 3,
            "Vertical offset must use the unpacked source size");
    require(first.size == 2662 / 2048.f && first.growth == 5836 / 2048.f, "Size and growth truncation");
    require(near(first.alpha, 30.6f) && near(first.fade_rate, 18.87f), "Material and flow split");
    source.reverse = true;
    require(emitter.launch(source).value().velocity == vec3(1, .25f, 1), "Reverse sign or minimum speed");
    require(emitter.launch(source).value().velocity == vec3(2.5f, .625f, 2.5f), "Position speed did not wrap");
    emitter.reset();
    source.velocity = {0, -2, 2};
    const auto fallback = emitter.launch(source).value().velocity;
    const float root = std::sqrt(std::sqrt(8.f));
    require(near(fallback.x, .9375f * root) && near(fallback.y, .15625f * root) && near(fallback.z, .3125f * root),
            "Component sum fallback or reset phase");
}

void velocity_precision() {
    auto emitter = DustEmitter::load(parse_settings("dust", R"(
        board_direction_amount=1; velocity_direction_amount=1; speed_coefficient=5;
        canting_stream_percentage=0; number_of_positions=3;
        minimum_position_speed_coefficient=0; maximum_position_speed_coefficient=1;
    )"));
    const float unit = float(1 / std::sqrt(17.0));
    DustSource source{{}, {1,0,4}, {}, {unit,0,4*unit}, {}, 1, 0, false};
    require(emitter.launch(source).value().velocity == vec3(0),
            "Velocity aligned with the board must cancel the backward stream");
    emitter.reset();
    source.velocity = {1,0,0};
    source.direction = {};
    require(emitter.launch(source).value().velocity.x == 10.f / 3,
            "Rounding the position fraction changed the first launch velocity");
}

void flow() {
    auto emitter = DustEmitter::load(parse_settings("dust", R"(
        constant_material_flow=-.25; material_flow_percentage=.5;
        speed_material_amount=1; canting_material_amount=0; canting_boost=2;
        number_of_positions=3; minimum_position_speed_coefficient=0; maximum_position_speed_coefficient=3;
        board_side_normal_amount=1; speed_coefficient=1; canting_stream_percentage=1; canting_stream_length=1;
    )"));
    DustSource source{{}, {1, 0, 0}, {1, 0, 0}, {}, {}, .5f, 2, false};
    require(!emitter.launch(source), "Zero flow launched");
    source.material = 0;
    require(!emitter.launch(source), "Negative flow launched");
    source.material = 2;
    const auto first = emitter.launch(source).value();
    require(first.velocity.x == 4 && first.alpha == 255 && first.fade_rate == 63.75f,
            "Rejected flow advanced phase or opacity cap affected velocity");

    auto faint = DustEmitter::load(parse_settings("dust", R"(
        constant_material_flow=.125; number_of_positions=2; minimum_position_speed_coefficient=0;
        maximum_position_speed_coefficient=1; minimum_size=9; mat_amount_initial_size_coef=2;
        mat_amount_to_initial_size=1; base_growth=0; speed_growth_rate=-.35; canting_growth=0;
    )"));
    source.velocity = vec3(0);
    const auto packet = faint.launch(source).value();
    require(packet.alpha == 0 && packet.fade_rate == 31.875f, "Mover rejection must occur after launch");
    require(packet.size == 4, "Unsigned size wrap");
    source.velocity.x = 1;
    const auto second = faint.launch(source).value();
    require(second.velocity == vec3(0), "Zero opacity packet did not consume phase");
    require(second.growth == -716 / 2048.f, "Signed growth truncation");
}

void limits() {
    for (const char* input : {"emit_time=.009;", "emit_time=10.1;", "min_distance=-.01;", "min_distance=101;",
                              "number_of_positions=0;", "number_of_positions=1.5;", "number_of_positions=2147483648;",
                              "board_side_normal_amount=1e30;", "snow_color={1,1,-1};"}) {
        try {
            DustEmitter::load(parse_settings("dust", input));
        } catch (const std::runtime_error&) {
            continue;
        }
        throw std::runtime_error(input);
    }
    auto emitter = DustEmitter::load(parse_settings("dust", R"(
        emit_time=.01; min_distance=100; number_of_positions=2;
        minimum_position_speed_coefficient=0; maximum_position_speed_coefficient=1;
        dust_growth_speed_coef_linearity=0; canting_growth=0;
    )"));
    DustSource source{{}, {1, 0, 0}, {std::numeric_limits<float>::infinity(), 0, 0}, {}, {}, 1, 0, false};
    require(!emitter.launch(source), "Infinite direction reached the mover");
    source.side.x = 1;
    source.velocity.x = std::numeric_limits<float>::max();
    require(!emitter.launch(source), "Overflowing speed reached the mover");
    source.velocity.x = 1e17f;
    const auto large = emitter.launch(source).value();
    require(large.growth == 0 && large.velocity.x > 0 && std::isfinite(large.velocity.x),
            "Overflowing growth or invalid launch advanced phase");
}
} // namespace

int main() try {
    stream();
    velocity_precision();
    flow();
    limits();
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
